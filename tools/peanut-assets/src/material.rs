use std::{io::Cursor, path::Path, thread};

use anyhow::{Context, Result, bail, ensure};
use gltf::{
    json::{self, validation::Checked},
    material::AlphaMode,
    texture::{MagFilter, MinFilter, WrappingMode},
};
use image::{
    ColorType, DynamicImage, ImageDecoder, ImageFormat, Limits,
    codecs::{jpeg::JpegDecoder, png::PngDecoder},
};

use crate::dependencies::Dependencies;

const MAX_DIMENSION: u32 = 8192;
const MAX_ENCODED_BYTES: usize = 64 * 1024 * 1024;
const MAX_IMAGE_BYTES: u64 = 64 * 1024 * 1024;
const MAX_TOTAL_IMAGE_BYTES: u64 = 768 * 1024 * 1024;
const MAX_DECODE_GROUP: usize = 4;
const PARALLEL_MIN_IMAGE_BYTES: u64 = 4 * 1024 * 1024;

#[derive(Debug)]
pub struct Materials {
    /// Explicit materials, indexed in glTF document order.
    pub materials: Vec<Material>,
    /// One decoded image per glTF image index, regardless of texture or slot.
    pub images: Vec<Image>,
}

#[derive(Debug)]
pub struct Material {
    pub name: Option<String>,
    pub base_color: [f32; 4],
    pub metallic: f32,
    pub roughness: f32,
    pub emissive: [f32; 3],
    pub normal_scale: f32,
    pub occlusion_strength: f32,
    pub alpha_mode: AlphaMode,
    pub alpha_cutoff: f32,
    pub double_sided: bool,
    pub base_color_texture: Option<Binding>,
    /// Roughness in G, metallic in B.
    pub metallic_roughness_texture: Option<Binding>,
    pub emissive_texture: Option<Binding>,
    pub normal_texture: Option<Binding>,
    /// Occlusion in R.
    pub occlusion_texture: Option<Binding>,
}

impl Material {
    pub fn has_texture(&self) -> bool {
        self.base_color_texture.is_some()
            || self.metallic_roughness_texture.is_some()
            || self.emissive_texture.is_some()
            || self.normal_texture.is_some()
            || self.occlusion_texture.is_some()
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Binding {
    pub image: usize,
    pub tex_coord: u32,
    pub sampler: Sampler,
    pub color_space: ColorSpace,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ColorSpace {
    Linear,
    Srgb,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Sampler {
    pub wrap_s: WrappingMode,
    pub wrap_t: WrappingMode,
    /// `None` preserves glTF's unspecified filter rather than choosing a renderer policy.
    pub mag_filter: Option<MagFilter>,
    pub min_filter: Option<MinFilter>,
}

#[derive(Debug)]
pub enum Image {
    Rgba8(image::RgbaImage),
    Rgba16(image::ImageBuffer<image::Rgba<u16>, Vec<u16>>),
}

impl Image {
    pub fn dimensions(&self) -> (u32, u32) {
        match self {
            Self::Rgba8(pixels) => pixels.dimensions(),
            Self::Rgba16(pixels) => pixels.dimensions(),
        }
    }
}

impl Materials {
    /// Reads a top-left-origin texel without applying material factors, sampling or a normal remap.
    pub fn texel(&self, binding: &Binding, x: u32, y: u32) -> Result<[f32; 4]> {
        let image = self
            .images
            .get(binding.image)
            .with_context(|| format!("invalid image index {}", binding.image))?;
        let mut rgba = match image {
            Image::Rgba8(pixels) => pixels
                .get_pixel_checked(x, y)
                .map(|p| p.0.map(|c| f32::from(c) / 255.0)),
            Image::Rgba16(pixels) => pixels
                .get_pixel_checked(x, y)
                .map(|p| p.0.map(|c| f32::from(c) / 65535.0)),
        }
        .with_context(|| format!("texel ({x}, {y}) outside image {}", binding.image))?;
        if binding.color_space == ColorSpace::Srgb {
            for c in &mut rgba[..3] {
                *c = if *c <= 0.04045 {
                    *c / 12.92
                } else {
                    ((*c + 0.055) / 1.055).powf(2.4)
                };
            }
        }
        Ok(rgba)
    }
}

/// Loads core glTF materials. For relative image URIs, `root` is the canonical asset directory.
pub fn read_materials(doc: &gltf::Document, buffers: &[Vec<u8>], root: &Path) -> Result<Materials> {
    read_materials_with_dependencies(doc, buffers, root, None)
}

pub(crate) fn read_materials_with_dependencies(
    doc: &gltf::Document,
    buffers: &[impl AsRef<[u8]>],
    root: &Path,
    dependencies: Option<&mut Dependencies>,
) -> Result<Materials> {
    // Read checked indices and enums explicitly: the higher-level glTF accessors can
    // panic on invalid references if the caller created an unvalidated Document.
    let json = doc.as_json();
    let samplers = json
        .samplers
        .iter()
        .enumerate()
        .map(|(i, sampler)| read_sampler(sampler).with_context(|| format!("sampler {i}")))
        .collect::<Result<Vec<_>>>()?;
    let textures = json
        .textures
        .iter()
        .enumerate()
        .map(|(i, texture)| {
            let image = texture.source.value();
            ensure!(
                image < json.images.len(),
                "texture {i}: invalid image index {image}"
            );
            let sampler = match texture.sampler {
                Some(index) => *samplers.get(index.value()).with_context(|| {
                    format!("texture {i}: invalid sampler index {}", index.value())
                })?,
                None => Sampler::default(),
            };
            Ok((image, sampler))
        })
        .collect::<Result<Vec<_>>>()?;
    let materials = json
        .materials
        .iter()
        .enumerate()
        .map(|(i, material)| {
            read_material(material, &textures).with_context(|| format!("material {i}"))
        })
        .collect::<Result<Vec<_>>>()?;

    let images = decode_images(
        json,
        buffers,
        root,
        dependencies,
        MAX_TOTAL_IMAGE_BYTES,
        PARALLEL_MIN_IMAGE_BYTES,
    )?;
    Ok(Materials { materials, images })
}

fn checked<T: Copy>(value: Checked<T>, field: &str) -> Result<T> {
    match value {
        Checked::Valid(value) => Ok(value),
        Checked::Invalid => bail!("invalid {field}"),
    }
}

fn read_sampler(sampler: &json::texture::Sampler) -> Result<Sampler> {
    Ok(Sampler {
        wrap_s: checked(sampler.wrap_s, "wrapS")?,
        wrap_t: checked(sampler.wrap_t, "wrapT")?,
        mag_filter: sampler
            .mag_filter
            .map(|f| checked(f, "magFilter"))
            .transpose()?,
        min_filter: sampler
            .min_filter
            .map(|f| checked(f, "minFilter"))
            .transpose()?,
    })
}

fn read_material(material: &json::Material, textures: &[(usize, Sampler)]) -> Result<Material> {
    let pbr = &material.pbr_metallic_roughness;
    let base_color = pbr.base_color_factor.0;
    let metallic = pbr.metallic_factor.0;
    let roughness = pbr.roughness_factor.0;
    let emissive = material.emissive_factor.0;
    let normal_scale = material.normal_texture.as_ref().map_or(1.0, |t| t.scale);
    let occlusion_strength = material
        .occlusion_texture
        .as_ref()
        .map_or(1.0, |t| t.strength.0);
    let alpha_cutoff = material.alpha_cutoff.unwrap_or_default().0;
    for (field, values) in [
        ("baseColorFactor", base_color.as_slice()),
        ("metallicFactor", std::slice::from_ref(&metallic)),
        ("roughnessFactor", std::slice::from_ref(&roughness)),
        ("emissiveFactor", emissive.as_slice()),
        (
            "occlusionTexture.strength",
            std::slice::from_ref(&occlusion_strength),
        ),
    ] {
        ensure!(
            values.iter().all(|v| (0.0..=1.0).contains(v)),
            "invalid {field}"
        );
    }
    ensure!(
        alpha_cutoff.is_finite() && alpha_cutoff >= 0.0,
        "invalid alphaCutoff"
    );
    ensure!(normal_scale.is_finite(), "invalid normalTexture.scale");

    let bind =
        |slot: &str, reference: Option<(usize, u32)>, color_space| -> Result<Option<Binding>> {
            let Some((index, tex_coord)) = reference else {
                return Ok(None);
            };
            ensure!(
                tex_coord == 0,
                "{slot}: only TEXCOORD_0 is supported, found TEXCOORD_{tex_coord}"
            );
            let &(image, sampler) = textures
                .get(index)
                .with_context(|| format!("{slot}: invalid texture index {index}"))?;
            Ok(Some(Binding {
                image,
                tex_coord,
                sampler,
                color_space,
            }))
        };
    let info = |t: &Option<json::texture::Info>| t.as_ref().map(|t| (t.index.value(), t.tex_coord));
    use ColorSpace::{Linear, Srgb};
    Ok(Material {
        name: material.name.clone(),
        base_color,
        metallic,
        roughness,
        emissive,
        normal_scale,
        occlusion_strength,
        alpha_mode: checked(material.alpha_mode, "alphaMode")?,
        alpha_cutoff,
        double_sided: material.double_sided,
        base_color_texture: bind("baseColorTexture", info(&pbr.base_color_texture), Srgb)?,
        metallic_roughness_texture: bind(
            "metallicRoughnessTexture",
            info(&pbr.metallic_roughness_texture),
            Linear,
        )?,
        emissive_texture: bind("emissiveTexture", info(&material.emissive_texture), Srgb)?,
        normal_texture: bind(
            "normalTexture",
            material
                .normal_texture
                .as_ref()
                .map(|t| (t.index.value(), t.tex_coord)),
            Linear,
        )?,
        occlusion_texture: bind(
            "occlusionTexture",
            material
                .occlusion_texture
                .as_ref()
                .map(|t| (t.index.value(), t.tex_coord)),
            Linear,
        )?,
    })
}

fn decode_images(
    doc: &json::Root,
    buffers: &[impl AsRef<[u8]>],
    root: &Path,
    mut dependencies: Option<&mut Dependencies>,
    mut remaining: u64,
    parallel_min_bytes: u64,
) -> Result<Vec<Image>> {
    let mut images = Vec::new();
    let mut group = Vec::with_capacity(MAX_DECODE_GROUP);
    for (i, image) in doc.images.iter().enumerate() {
        let mime = image.mime_type.as_ref().map(|mime| mime.0.as_str());
        if let (Some(index), None) = (image.buffer_view, image.uri.as_deref()) {
            let prepared = (|| {
                ensure!(mime.is_some(), "bufferView image requires mimeType");
                let bytes = image_view(doc, buffers, index.value())?;
                prepare_image(bytes, [mime, None], remaining)
            })();
            let (next, job) = match prepared {
                Ok(prepared) => prepared,
                Err(error) => {
                    // Do not let a later header/budget error hide an earlier decode error.
                    decode_group(&mut group, &mut images)?;
                    return Err(error).with_context(|| format!("image {i}"));
                }
            };
            if remaining - next >= parallel_min_bytes {
                group.push((i, job));
                if group.len() == MAX_DECODE_GROUP {
                    decode_group(&mut group, &mut images)?;
                }
            } else {
                decode_group(&mut group, &mut images)?;
                images.push(job().with_context(|| format!("image {i}"))?);
            }
            remaining = next;
        } else {
            // URI I/O (and dependency tracking) stays serial, in image index order.
            decode_group(&mut group, &mut images)?;
            let decoded = (|| {
                let (None, Some(uri)) = (image.buffer_view, image.uri.as_deref()) else {
                    bail!("image must specify exactly one of uri or bufferView");
                };
                let data_mime = uri
                    .strip_prefix("data:")
                    .and_then(|data| data.split_once(','))
                    .and_then(|(header, _)| header.split(';').next())
                    .filter(|mime| !mime.is_empty());
                let bytes = crate::source::read_uri(root, uri, dependencies.as_deref_mut())
                    .context("reading image URI")?;
                decode_image(&bytes, [mime, data_mime], &mut remaining)
            })()
            .with_context(|| format!("image {i}"))?;
            images.push(decoded);
        }
    }
    decode_group(&mut group, &mut images)?;
    Ok(images)
}

type ImageJob<'a> = Box<dyn FnOnce() -> Result<Image> + Send + 'a>;

fn decode_group(group: &mut Vec<(usize, ImageJob<'_>)>, images: &mut Vec<Image>) -> Result<()> {
    if group.len() <= 1 {
        if let Some((i, job)) = group.pop() {
            images.push(job().with_context(|| format!("image {i}"))?);
        }
        return Ok(());
    }

    let results = thread::scope(|scope| {
        let mut workers = Vec::with_capacity(group.len());
        let mut spawn_error = None;
        for (i, job) in group.drain(..) {
            match thread::Builder::new().spawn_scoped(scope, job) {
                Ok(worker) => workers.push((i, worker)),
                Err(error) => {
                    spawn_error = Some(
                        Err(error).with_context(|| format!("image {i}: starting decoder worker")),
                    );
                    break;
                }
            }
        }
        // Join every worker (even after a failure) so a panic cannot escape
        // the scope. Keep results in image order, not completion order.
        workers
            .into_iter()
            .map(|(i, worker)| {
                worker
                    .join()
                    .map_err(|_| anyhow::anyhow!("decoder worker panicked"))
                    .and_then(|result| result)
                    .with_context(|| format!("image {i}"))
            })
            .chain(spawn_error)
            .collect::<Vec<_>>()
    });
    for result in results {
        images.push(result?);
    }
    Ok(())
}

fn image_view<'a>(
    doc: &json::Root,
    buffers: &'a [impl AsRef<[u8]>],
    index: usize,
) -> Result<&'a [u8]> {
    let view = doc
        .buffer_views
        .get(index)
        .with_context(|| format!("invalid bufferView index {index}"))?;
    let buffer_index = view.buffer.value();
    let declared = doc
        .buffers
        .get(buffer_index)
        .with_context(|| format!("invalid buffer index {buffer_index}"))?;
    let buffer = buffers
        .get(buffer_index)
        .with_context(|| format!("missing bytes for buffer {buffer_index}"))?
        .as_ref();
    let start = view.byte_offset.map_or(0, |v| v.0);
    let end = start
        .checked_add(view.byte_length.0)
        .context("bufferView range overflow")?;
    ensure!(
        end <= declared.byte_length.0,
        "image bufferView outside declared buffer"
    );
    buffer
        .get(usize::try_from(start)?..usize::try_from(end)?)
        .context("image bufferView outside available buffer bytes")
}

fn budget_after_image(remaining: u64, w: u32, h: u32, sixteen_bit: bool) -> Result<u64> {
    let size = u64::from(w) * u64::from(h) * if sixteen_bit { 8 } else { 4 };
    ensure!(size <= MAX_IMAGE_BYTES, "decoded image exceeds byte limit");
    ensure!(size <= remaining, "decoded images exceed total byte limit");
    Ok(remaining - size)
}

fn decode_image(bytes: &[u8], mimes: [Option<&str>; 2], remaining: &mut u64) -> Result<Image> {
    let (next, job) = prepare_image(bytes, mimes, *remaining)?;
    let image = job()?;
    *remaining = next;
    Ok(image)
}

fn prepare_image<'a>(
    bytes: &'a [u8],
    mimes: [Option<&str>; 2],
    remaining: u64,
) -> Result<(u64, ImageJob<'a>)> {
    ensure!(
        bytes.len() <= MAX_ENCODED_BYTES,
        "encoded image exceeds byte limit"
    );
    let format = image::guess_format(bytes).context("unknown image format")?;
    let mime = match format {
        ImageFormat::Png => "image/png",
        ImageFormat::Jpeg => "image/jpeg",
        _ => bail!("only PNG and JPEG images are supported"),
    };
    for declared in mimes.into_iter().flatten() {
        ensure!(
            declared.eq_ignore_ascii_case(mime),
            "image MIME type does not match {mime}"
        );
    }

    let mut limits = Limits::default();
    limits.max_image_width = Some(MAX_DIMENSION);
    limits.max_image_height = Some(MAX_DIMENSION);
    limits.max_alloc = Some(MAX_IMAGE_BYTES);
    let bytes = Cursor::new(bytes);
    let header = "reading image header or dimension limit exceeded";
    // ImageReader erases Send; keep the concrete codecs so each prepared
    // decoder moves to its worker without rereading the encoded bytes.
    if format == ImageFormat::Png {
        let decoder = PngDecoder::with_limits(bytes, limits.clone()).context(header)?;
        prepare_decoder(decoder, limits, remaining)
    } else {
        let decoder = JpegDecoder::new(bytes).context(header)?;
        prepare_decoder(decoder, limits, remaining)
    }
}

fn prepare_decoder<'a>(
    mut decoder: impl ImageDecoder + Send + 'a,
    limits: Limits,
    remaining: u64,
) -> Result<(u64, ImageJob<'a>)> {
    decoder
        .set_limits(limits)
        .context("reading image header or dimension limit exceeded")?;
    let (w, h) = decoder.dimensions();
    ensure!(
        w > 0 && h > 0 && w <= MAX_DIMENSION && h <= MAX_DIMENSION,
        "invalid image dimensions {w}x{h}"
    );
    let sixteen_bit = matches!(
        decoder.color_type(),
        ColorType::L16 | ColorType::La16 | ColorType::Rgb16 | ColorType::Rgba16
    );
    let next = budget_after_image(remaining, w, h, sixteen_bit)?;
    let job = Box::new(move || {
        let decoded = DynamicImage::from_decoder(decoder).context("decoding image")?;
        Ok(if sixteen_bit {
            Image::Rgba16(decoded.into_rgba16())
        } else {
            Image::Rgba8(decoded.into_rgba8())
        })
    });
    Ok((next, job))
}

#[cfg(test)]
mod tests {
    use super::*;
    use base64::{Engine, engine::general_purpose::STANDARD};
    use image::{
        ExtendedColorType, ImageEncoder,
        codecs::{jpeg::JpegEncoder, png::PngEncoder},
    };
    use serde_json::{Value, json};

    fn load(fields: Value, buffers: &[Vec<u8>], root: &Path) -> Result<Materials> {
        let mut fields = fields;
        fields["asset"] = json!({"version": "2.0"});
        let gltf = gltf::Gltf::from_slice_without_validation(&serde_json::to_vec(&fields)?)?;
        read_materials(&gltf.document, buffers, root)
    }

    fn png(w: u32, h: u32, rgba: &[u8]) -> Vec<u8> {
        let mut bytes = Vec::new();
        PngEncoder::new(&mut bytes)
            .write_image(rgba, w, h, ExtendedColorType::Rgba8)
            .unwrap();
        bytes
    }

    fn embedded(bytes: &[u8], mime: &str) -> String {
        format!("data:{mime};base64,{}", STANDARD.encode(bytes))
    }

    #[test]
    fn shared_png_preserves_slot_color_spaces_layout_and_sampler() -> Result<()> {
        let bytes = png(
            2,
            2,
            &[
                128, 10, 255, 64, 204, 128, 230, 255, 0, 255, 0, 255, 0, 0, 255, 255,
            ],
        );
        let mut buffer = vec![0; 4];
        buffer.extend(&bytes);
        let materials = load(
            json!({
                "buffers": [{"byteLength": buffer.len()}],
                "bufferViews": [{"buffer": 0, "byteOffset": 4, "byteLength": bytes.len()}],
                "images": [{"bufferView": 0, "mimeType": "image/png"}],
                "samplers": [{"wrapS": 33071, "wrapT": 33648, "magFilter": 9728, "minFilter": 9987}],
                "textures": [{"source": 0, "sampler": 0}, {"source": 0}],
                "materials": [{
                    "name": "shared",
                    "pbrMetallicRoughness": {
                        "baseColorFactor": [0.25, 0.5, 0.75, 1],
                        "baseColorTexture": {"index": 0},
                        "metallicFactor": 0.25,
                        "roughnessFactor": 0.75,
                        "metallicRoughnessTexture": {"index": 1}
                    },
                    "normalTexture": {"index": 1, "scale": 0.4},
                    "emissiveTexture": {"index": 1},
                    "emissiveFactor": [0.5, 0.25, 1],
                    "occlusionTexture": {"index": 1, "strength": 0.25},
                    "alphaMode": "MASK", "alphaCutoff": 0.25, "doubleSided": true
                }, {}]
            }),
            &[buffer],
            Path::new("."),
        )?;
        let material = &materials.materials[0];
        assert!(material.has_texture());
        assert_eq!(material.name.as_deref(), Some("shared"));
        assert_eq!(material.base_color, [0.25, 0.5, 0.75, 1.0]);
        assert_eq!(material.metallic, 0.25);
        assert_eq!(material.roughness, 0.75);
        assert_eq!(material.emissive, [0.5, 0.25, 1.0]);
        assert_eq!(material.normal_scale, 0.4);
        assert_eq!(material.occlusion_strength, 0.25);
        assert_eq!(material.alpha_mode, AlphaMode::Mask);
        assert_eq!(material.alpha_cutoff, 0.25);
        assert!(material.double_sided);
        assert_eq!(materials.images.len(), 1);
        assert_eq!(materials.images[0].dimensions(), (2, 2));

        let base = material.base_color_texture.unwrap();
        let normal = material.normal_texture.unwrap();
        let metallic_roughness = material.metallic_roughness_texture.unwrap();
        let emissive = material.emissive_texture.unwrap();
        let occlusion = material.occlusion_texture.unwrap();
        assert_eq!(
            base.sampler,
            Sampler {
                wrap_s: WrappingMode::ClampToEdge,
                wrap_t: WrappingMode::MirroredRepeat,
                mag_filter: Some(MagFilter::Nearest),
                min_filter: Some(MinFilter::LinearMipmapLinear),
            }
        );
        assert_eq!(normal.sampler.wrap_s, WrappingMode::Repeat);
        assert_eq!(normal.sampler.wrap_t, WrappingMode::Repeat);
        assert_eq!(normal.sampler.mag_filter, None);
        assert_eq!(normal.sampler.min_filter, None);
        assert_eq!(normal, metallic_roughness);
        assert_eq!(normal, occlusion);
        assert_eq!(base.image, normal.image);
        assert_eq!(emissive.image, normal.image);

        let pixel = materials.texel(&base, 0, 0)?;
        assert!((pixel[0] - 0.215_860_5).abs() < 1e-6);
        assert!((pixel[1] - 10.0 / 255.0 / 12.92).abs() < 1e-6);
        assert_eq!(pixel[2..], [1.0, 64.0 / 255.0]);
        assert_eq!(materials.texel(&emissive, 0, 0)?, pixel);
        assert_eq!(
            materials.texel(&normal, 1, 0)?,
            [204.0 / 255.0, 128.0 / 255.0, 230.0 / 255.0, 1.0]
        );
        assert_eq!(materials.texel(&base, 0, 1)?, [0.0, 1.0, 0.0, 1.0]);
        assert!(materials.texel(&base, 2, 0).is_err());
        assert!(
            materials
                .texel(&Binding { image: 1, ..base }, 0, 0)
                .is_err()
        );

        let defaults = &materials.materials[1];
        assert!(!defaults.has_texture());
        assert_eq!(defaults.base_color, [1.0; 4]);
        assert_eq!(defaults.emissive, [0.0; 3]);
        assert_eq!(defaults.metallic, 1.0);
        assert_eq!(defaults.roughness, 1.0);
        assert_eq!(defaults.alpha_mode, AlphaMode::Opaque);
        assert_eq!(defaults.alpha_cutoff, 0.5);
        assert!(!defaults.double_sided);
        assert!(defaults.base_color_texture.is_none());
        assert_eq!(defaults.normal_scale, 1.0);
        assert_eq!(defaults.occlusion_strength, 1.0);
        Ok(())
    }

    #[test]
    fn reads_data_uri_and_sandbox_relative_jpeg() -> Result<()> {
        use std::{
            fs,
            path::PathBuf,
            time::{SystemTime, UNIX_EPOCH},
        };
        struct Temp(PathBuf);
        impl Drop for Temp {
            fn drop(&mut self) {
                let _ = fs::remove_file(self.0.join("texture.jpg"));
                let _ = fs::remove_dir(&self.0);
            }
        }

        let dir = std::env::temp_dir().join(format!(
            "peanut-assets-material-{}-{}",
            std::process::id(),
            SystemTime::now().duration_since(UNIX_EPOCH)?.as_nanos()
        ));
        fs::create_dir(&dir)?;
        let root = Temp(dir);
        let canonical_root = root.0.canonicalize()?;
        let mut jpeg = Vec::new();
        JpegEncoder::new(&mut jpeg).encode(&[128], 1, 1, ExtendedColorType::L8)?;
        fs::write(root.0.join("texture.jpg"), jpeg)?;
        let data = embedded(&png(1, 1, &[255, 0, 0, 128]), "image/png");
        let materials = load(
            json!({
                "images": [{"uri": "texture.jpg"}, {"uri": data}],
                "textures": [{"source": 0}, {"source": 1}],
                "materials": [
                    {"occlusionTexture": {"index": 0}},
                    {"normalTexture": {"index": 1}}
                ]
            }),
            &[],
            &canonical_root,
        )?;
        let occlusion = materials.materials[0].occlusion_texture.unwrap();
        let normal = materials.materials[1].normal_texture.unwrap();
        assert_eq!(occlusion.image, 0);
        assert_eq!(normal.image, 1);
        let gray = materials.texel(&occlusion, 0, 0)?;
        assert!((gray[0] - 128.0 / 255.0).abs() < 0.01);
        assert_eq!(gray[0], gray[1]);
        assert_eq!(gray[0], gray[2]);
        assert_eq!(gray[3], 1.0);
        assert_eq!(
            materials.texel(&normal, 0, 0)?,
            [1.0, 0.0, 0.0, 128.0 / 255.0]
        );
        Ok(())
    }

    #[test]
    fn retains_sixteen_bit_png_samples() -> Result<()> {
        let mut bytes = Vec::new();
        PngEncoder::new(&mut bytes).write_image(
            &2571u16.to_ne_bytes(),
            1,
            1,
            ExtendedColorType::L16,
        )?;
        let materials = load(
            json!({
                "images": [{"uri": embedded(&bytes, "image/png")}],
                "textures": [{"source": 0}],
                "materials": [{"occlusionTexture": {"index": 0}}]
            }),
            &[],
            Path::new("."),
        )?;
        let binding = materials.materials[0].occlusion_texture.unwrap();
        assert_eq!(
            materials.texel(&binding, 0, 0)?,
            [2571.0 / 65535.0, 2571.0 / 65535.0, 2571.0 / 65535.0, 1.0]
        );
        assert!(matches!(materials.images[0], Image::Rgba16(_)));
        Ok(())
    }

    #[test]
    fn invalid_references_uv_sets_and_enums_report_errors() {
        for (fields, message) in [
            (json!({"textures": [{"source": 9}]}), "invalid image index"),
            (
                json!({"textures": [{"source": 0, "sampler": 3}], "images":[{}]}),
                "invalid sampler index",
            ),
            (json!({"samplers": [{"wrapT": 0}]}), "invalid wrapT"),
            (
                json!({"materials": [{"alphaMode": "UNKNOWN"}]}),
                "invalid alphaMode",
            ),
            (
                json!({"materials": [{"normalTexture":{"index": 5}}]}),
                "invalid texture index",
            ),
            (
                json!({"materials": [{"normalTexture":{"index": 0, "texCoord": 1}}]}),
                "only TEXCOORD_0",
            ),
            (
                json!({"images": [{"bufferView":0, "mimeType": "image/png"}]}),
                "invalid bufferView index",
            ),
            (
                json!({"images": [{"bufferView":0, "mimeType": "image/png"}], "bufferViews":[{"buffer":0,"byteLength":9}]}),
                "invalid buffer index",
            ),
        ] {
            let error = load(fields, &[], Path::new(".")).unwrap_err();
            assert!(format!("{error:#}").contains(message), "{error:#}");
        }
        let error = load(
            json!({
                "images": [{"bufferView": 0, "mimeType": "image/png"}],
                "buffers": [{"byteLength": 16}],
                "bufferViews": [{"buffer": 0, "byteOffset": 8, "byteLength": 9}]
            }),
            &[vec![0; 20]],
            Path::new("."),
        )
        .unwrap_err();
        assert!(format!("{error:#}").contains("outside declared buffer"));
    }

    fn image_views(items: &[(&[u8], &str)]) -> Result<(json::Root, [Vec<u8>; 1])> {
        let mut views = Vec::new();
        let mut images = Vec::new();
        let mut buffer = Vec::new();
        for (index, (bytes, mime)) in items.iter().enumerate() {
            views.push(json!({
                "buffer": 0, "byteOffset": buffer.len(), "byteLength": bytes.len()
            }));
            images.push(json!({"bufferView": index, "mimeType": mime}));
            buffer.extend_from_slice(bytes);
        }
        let doc = serde_json::from_value(json!({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": buffer.len()}],
            "bufferViews": views,
            "images": images
        }))?;
        Ok((doc, [buffer]))
    }

    #[test]
    fn parallel_image_groups_preserve_order_across_mixed_formats() -> Result<()> {
        let a = png(1, 1, &[2, 3, 4, 5]);
        let b = png(2, 1, &[6; 8]);
        let d = png(1, 2, &[7; 8]);
        let mut jpeg = Vec::new();
        JpegEncoder::new(&mut jpeg).encode(&[8; 9], 3, 1, ExtendedColorType::Rgb8)?;
        let (doc, buffers) = image_views(&[
            (&a, "image/png"),
            (&jpeg, "image/jpeg"),
            (&b, "image/png"),
            (&d, "image/png"),
            (&a, "image/png"),
        ])?;
        let parallel = decode_images(&doc, &buffers, Path::new("."), None, 64, 1)?;
        let serial = decode_images(&doc, &buffers, Path::new("."), None, 64, u64::MAX)?;
        assert_eq!(
            parallel.iter().map(Image::dimensions).collect::<Vec<_>>(),
            [(1, 1), (3, 1), (2, 1), (1, 2), (1, 1)]
        );
        for (parallel, serial) in parallel.iter().zip(serial.iter()) {
            match (parallel, serial) {
                (Image::Rgba8(parallel), Image::Rgba8(serial)) => assert_eq!(parallel, serial),
                _ => panic!("expected 8-bit images"),
            }
        }
        Ok(())
    }

    #[test]
    fn parallel_image_budget_is_checked_before_decoding_and_keeps_first_error() -> Result<()> {
        let png = png(1, 1, &[0; 4]);
        let mut corrupt = png.clone();
        let idat = png.windows(4).position(|bytes| bytes == b"IDAT").unwrap();
        let len = u32::from_be_bytes(png[idat - 4..idat].try_into()?);
        corrupt[idat + 4 + len as usize] ^= 1; // IDAT CRC; preflight still reads the valid header.
        let (doc, buffers) = image_views(&[
            (&png, "image/png"),
            (&png, "image/png"),
            (&corrupt, "image/png"),
        ])?;
        let err = decode_images(&doc, &buffers, Path::new("."), None, 8, 1).unwrap_err();
        assert_eq!(
            format!("{err:#}"),
            "image 2: decoded images exceed total byte limit"
        );

        let (doc, buffers) = image_views(&[
            (&corrupt, "image/png"),
            (&png, "image/png"),
            (&png, "image/png"),
        ])?;
        let err = decode_images(&doc, &buffers, Path::new("."), None, 8, 1).unwrap_err();
        assert!(format!("{err:#}").starts_with("image 0: decoding image"));
        Ok(())
    }

    #[test]
    fn reports_worker_panics_in_image_order() {
        let mut group: Vec<(usize, ImageJob<'_>)> = vec![
            (4, Box::new(|| panic!("injected worker panic"))),
            (5, Box::new(|| bail!("later worker failed"))),
        ];
        let err = decode_group(&mut group, &mut Vec::new()).unwrap_err();
        assert_eq!(format!("{err:#}"), "image 4: decoder worker panicked");
    }

    #[test]
    fn decoded_budget_handles_many_2k_images() -> Result<()> {
        // ABeautifulGame has 33 distinct 2K maps. Exercise the actual preflight
        // without allocating hundreds of MiB of pixels in the test process.
        let mut remaining = MAX_TOTAL_IMAGE_BYTES;
        for _ in 0..33 {
            remaining = budget_after_image(remaining, 2048, 2048, false)?;
        }
        assert_eq!(remaining, 240 * 1024 * 1024);
        for _ in 0..15 {
            remaining = budget_after_image(remaining, 2048, 2048, false)?;
        }
        assert_eq!(remaining, 0);
        assert!(budget_after_image(remaining, 1, 1, false).is_err());
        assert!(budget_after_image(MAX_TOTAL_IMAGE_BYTES, 4096, 4096, true).is_err());
        Ok(())
    }

    #[test]
    fn corrupt_images_and_exhausted_budgets_fail() {
        let invalid = load(
            json!({
                "images": [{"uri": embedded(b"\x89PNG\r\n\x1a\ninvalid", "image/png")}]
            }),
            &[],
            Path::new("."),
        )
        .unwrap_err();
        assert!(format!("{invalid:#}").contains("image 0"));

        let bytes = png(1, 1, &[0; 4]);
        let invalid = load(
            json!({
                "images": [{"uri": embedded(&bytes, "image/jpeg")}]
            }),
            &[],
            Path::new("."),
        )
        .unwrap_err();
        assert!(format!("{invalid:#}").contains("MIME type"));

        let mut remaining = 7;
        decode_image(&bytes, [None; 2], &mut remaining).unwrap();
        assert_eq!(remaining, 3);
        assert!(
            decode_image(&bytes, [None; 2], &mut remaining)
                .unwrap_err()
                .to_string()
                .contains("total byte limit")
        );

        let w = MAX_DIMENSION + 1;
        let wide = png(w, 1, &vec![0; (4 * w) as usize]);
        let mut remaining = MAX_TOTAL_IMAGE_BYTES;
        assert!(
            decode_image(&wide, [None; 2], &mut remaining)
                .unwrap_err()
                .to_string()
                .contains("dimension")
        );
    }
}
