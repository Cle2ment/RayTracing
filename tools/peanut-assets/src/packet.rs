//! Little-endian RAYSCENE writer for validated scene snapshots and editor metadata.
use std::io::Write;

use anyhow::{Context, Result, ensure};
use gltf::material::AlphaMode;

use crate::{
    material::{Binding, Image, Material},
    scene::{Camera, Scene},
};

const MAX_BYTES: u64 = 1 << 30;
const MAX_RECORDS: usize = 65_536;
const MAX_INSTANCES: usize = 1_000_000;
const MAX_NODES: usize = 1_000_000;
const MAX_NAME_BYTES: usize = 4096;
const MAX_TOTAL_NAME_BYTES: usize = 16 << 20;
const MAX_GEOMETRY: usize = 4_000_000;
const ABSENT: u32 = u32::MAX;
pub(crate) const MAGIC: &[u8; 8] = b"RAYSCENE";
pub(crate) const EDITOR_VERSION: u32 = 2;

/// Serializes a validated scene snapshot as v1. Limit errors leave the writer untouched;
/// an I/O error may leave partial output. The caller owns flushing and publication.
pub fn write(scene: &Scene, writer: impl Write) -> Result<()> {
    write_packet(scene, writer, false)
}

/// Serializes v2, appending editor node names and hierarchy in ascending ID order.
/// After the v1 camera records: u32 count, then (u64 ID, u64 parent or zero,
/// u32 UTF-8 byte count, name bytes) per node, all integers little-endian.
/// The render data is unchanged; this is not a persistent editor document.
pub fn write_editor(scene: &Scene, writer: impl Write) -> Result<()> {
    write_packet(scene, writer, true)
}

fn write_packet(scene: &Scene, writer: impl Write, editor: bool) -> Result<()> {
    let asset = scene.asset();
    let snapshot = scene.snapshot();
    let cameras = scene
        .document()
        .nodes()
        .iter()
        .filter_map(|(&id, node)| node.camera.as_ref().map(|camera| (id, camera)));
    let camera_count = cameras.clone().count();
    check_limits(scene, camera_count, editor)?;

    let mut out = Packet(writer);
    out.0.write_all(MAGIC)?;
    out.words([
        if editor { EDITOR_VERSION } else { 1 },
        index(asset.meshes.len())?,
        index(snapshot.instances.len())?,
        index(asset.materials.materials.len())?,
        index(asset.materials.images.len())?,
        index(camera_count)?,
    ])?;

    for mesh in &asset.meshes {
        out.words([
            index(mesh.positions.len())?,
            index(mesh.triangles.len())?,
            index(mesh.primitives.len())?,
        ])?;
        out.vectors(&mesh.positions)?;
        for &triangle in &mesh.triangles {
            out.words(triangle)?;
        }
        for primitive in &mesh.primitives {
            let mut flags = 0;
            if primitive.normals.is_some() {
                flags |= 1;
            }
            if primitive.tangents.is_some() {
                flags |= 2;
            }
            if primitive.uvs.is_some() {
                flags |= 4;
            }
            out.words([
                index(primitive.vertices.len())?,
                index(primitive.triangles.len())?,
                primitive.material.map(index).transpose()?.unwrap_or(ABSENT),
                flags,
            ])?;
            out.vectors(primitive.normals.as_deref().unwrap_or_default())?;
            out.vectors(primitive.tangents.as_deref().unwrap_or_default())?;
            out.vectors(primitive.uvs.as_deref().unwrap_or_default())?;
        }
    }

    for instance in &snapshot.instances {
        out.0.write_all(&instance.object.to_le_bytes())?;
        out.words([index(instance.mesh)?])?;
        out.transform(instance.world)?;
        out.words([index(instance.overrides.len())?])?;
        for (&slot, &material) in &instance.overrides {
            out.words([index(slot)?, index(material)?])?;
        }
    }

    for material in &asset.materials.materials {
        out.floats(material.base_color)?;
        out.floats([material.metallic, material.roughness])?;
        out.floats(material.emissive)?;
        out.floats([
            material.normal_scale,
            material.occlusion_strength,
            material.alpha_cutoff,
        ])?;
        out.words([
            match material.alpha_mode {
                AlphaMode::Opaque => 0,
                AlphaMode::Mask => 1,
                AlphaMode::Blend => 2,
            },
            u32::from(material.double_sided),
        ])?;
        for binding in bindings(material) {
            match binding {
                None => out.words([ABSENT])?,
                Some(binding) => out.words([
                    index(binding.image)?,
                    binding.sampler.wrap_s.as_gl_enum(),
                    binding.sampler.wrap_t.as_gl_enum(),
                    binding.sampler.mag_filter.map_or(0, |f| f.as_gl_enum()),
                    binding.sampler.min_filter.map_or(0, |f| f.as_gl_enum()),
                ])?,
            }
        }
    }

    for image in &asset.materials.images {
        let (width, height) = image.dimensions();
        match image {
            Image::Rgba8(pixels) => {
                out.words([width, height, 8])?;
                out.0.write_all(pixels.as_raw())?;
            }
            Image::Rgba16(pixels) => {
                out.words([width, height, 16])?;
                // Convert in bounded blocks without relying on native endianness.
                let mut bytes = [0; 8192];
                for block in pixels.as_raw().chunks(bytes.len() / 2) {
                    let span = &mut bytes[..2 * block.len()];
                    for (encoded, sample) in span.as_chunks_mut::<2>().0.iter_mut().zip(block) {
                        *encoded = sample.to_le_bytes();
                    }
                    out.0.write_all(span)?;
                }
            }
        }
    }

    for (id, camera) in cameras {
        out.0.write_all(&id.to_le_bytes())?;
        out.transform(snapshot.worlds[&id])?;
        let (kind, values) = match *camera {
            Camera::Perspective {
                yfov,
                aspect,
                near,
                far,
            } => (0, [yfov, aspect.unwrap_or(0.0), near, far.unwrap_or(0.0)]),
            Camera::Orthographic {
                xmag,
                ymag,
                near,
                far,
            } => (1, [xmag, ymag, near, far]),
        };
        out.words([kind])?;
        out.floats(values)?;
    }
    if editor {
        let nodes = scene.document().nodes();
        out.words([index(nodes.len())?])?;
        for (&id, node) in nodes {
            out.0.write_all(&id.to_le_bytes())?;
            out.0.write_all(&node.parent.unwrap_or(0).to_le_bytes())?;
            out.words([index(node.name.len())?])?;
            out.0.write_all(node.name.as_bytes())?;
        }
    }
    Ok(())
}

fn index(value: usize) -> Result<u32> {
    u32::try_from(value).context("RAYSCENE integer exceeds u32")
}

fn bindings(material: &Material) -> [Option<Binding>; 5] {
    [
        material.base_color_texture,
        material.metallic_roughness_texture,
        material.emissive_texture,
        material.normal_texture,
        material.occlusion_texture,
    ]
}

fn check_limits(scene: &Scene, camera_count: usize, editor: bool) -> Result<()> {
    let asset = scene.asset();
    let instances = &scene.snapshot().instances;
    for (label, count, min, max) in [
        ("meshes", asset.meshes.len(), 1, MAX_RECORDS),
        ("instances", instances.len(), 1, MAX_INSTANCES),
        ("materials", asset.materials.materials.len(), 0, MAX_RECORDS),
        ("images", asset.materials.images.len(), 0, MAX_RECORDS),
        ("cameras", camera_count, 0, MAX_RECORDS),
    ] {
        ensure!(
            (min..=max).contains(&count),
            "RAYSCENE {label} count {count} outside {min}..={max}"
        );
    }

    let mut bytes = 32;
    let mut add = |count: usize, width: u64| -> Result<()> {
        bytes = (count as u64)
            .checked_mul(width)
            .and_then(|size| size.checked_add(bytes))
            .filter(|&total| total <= MAX_BYTES)
            .context("RAYSCENE packet exceeds 1 GiB")?;
        Ok(())
    };
    let mut vertices = MAX_GEOMETRY;
    let mut triangles = MAX_GEOMETRY;
    for mesh in &asset.meshes {
        vertices = vertices
            .checked_sub(mesh.positions.len())
            .context("RAYSCENE vertex limit exceeded")?;
        triangles = triangles
            .checked_sub(mesh.triangles.len())
            .context("RAYSCENE triangle limit exceeded")?;
        add(1, 12)?;
        add(mesh.positions.len(), 12)?;
        add(mesh.triangles.len(), 12)?;
        add(mesh.primitives.len(), 16)?;
        for primitive in &mesh.primitives {
            add(primitive.normals.as_ref().map_or(0, Vec::len), 12)?;
            add(primitive.tangents.as_ref().map_or(0, Vec::len), 16)?;
            add(primitive.uvs.as_ref().map_or(0, Vec::len), 8)?;
        }
    }
    add(instances.len(), 64)?;
    for instance in instances {
        add(instance.overrides.len(), 8)?;
    }
    add(asset.materials.materials.len(), 76)?;
    for material in &asset.materials.materials {
        add(bindings(material).into_iter().flatten().count(), 16)?;
    }
    add(asset.materials.images.len(), 12)?;
    for image in &asset.materials.images {
        match image {
            Image::Rgba8(pixels) => add(pixels.as_raw().len(), 1)?,
            Image::Rgba16(pixels) => add(pixels.as_raw().len(), 2)?,
        }
    }
    add(camera_count, 76)?;
    if editor {
        let nodes = scene.document().nodes();
        ensure!(nodes.len() <= MAX_NODES, "RAYSCENE node limit exceeded");
        add(1, 4)?;
        add(nodes.len(), 20)?;
        let mut names_left = MAX_TOTAL_NAME_BYTES;
        // Document's map guarantees unique IDs, and the snapshot guarantees valid parents.
        for (&id, node) in nodes {
            ensure!(id != 0, "RAYSCENE node ID must be nonzero");
            let name = node.name.as_bytes();
            ensure!(
                name.len() <= MAX_NAME_BYTES && !name.contains(&0),
                "RAYSCENE node {id} has an invalid name"
            );
            names_left = names_left
                .checked_sub(name.len())
                .context("RAYSCENE node name budget exceeded")?;
            add(name.len(), 1)?;
        }
    }
    Ok(())
}

struct Packet<W>(W);

impl<W: Write> Packet<W> {
    fn words<const N: usize>(&mut self, values: [u32; N]) -> std::io::Result<()> {
        for value in values {
            self.0.write_all(&value.to_le_bytes())?;
        }
        Ok(())
    }

    fn floats<const N: usize>(&mut self, values: [f32; N]) -> std::io::Result<()> {
        self.words(values.map(f32::to_bits))
    }

    fn vectors<const N: usize>(&mut self, vectors: &[[f32; N]]) -> std::io::Result<()> {
        for &values in vectors {
            self.floats(values)?;
        }
        Ok(())
    }

    fn transform(&mut self, matrix: glam::Mat4) -> std::io::Result<()> {
        for row in 0..3 {
            self.floats(matrix.row(row).to_array())?;
        }
        Ok(())
    }
}
