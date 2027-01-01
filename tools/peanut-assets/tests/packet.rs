use std::{
    fs,
    io::{self, Write},
    path::{Path, PathBuf},
    process::{Command, Output},
    sync::atomic::{AtomicUsize, Ordering},
};

use anyhow::Result;
use base64::{Engine, engine::general_purpose::STANDARD};
use image::{ExtendedColorType, ImageEncoder, codecs::png::PngEncoder};
use peanut_assets::{
    packet,
    scene::{Camera, Scene},
};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};

const POSITIONS: [[f32; 3]; 3] = [[0., 0., 0.], [1., 0., 0.], [0., 1., 0.]];
const NORMAL: [[f32; 3]; 3] = [[0., 0., 1.]; 3];
const TANGENT: [[f32; 4]; 3] = [[1., 0., 0., -1.]; 3];
const UV: [[f32; 2]; 3] = [[0.25, 0.25], [0.75, 0.25], [0.25, 0.75]];
const IDENTITY: [f32; 12] = [1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0.];
const WORLD: [f32; 12] = [-2., 0., 0., 5., 0., 3., 0., 2., 0., 0., 1., -2.];

struct Temp(PathBuf);

impl Temp {
    fn new() -> io::Result<Self> {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        loop {
            let path = std::env::temp_dir().join(format!(
                "peanut-packet-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            match fs::create_dir(&path) {
                Ok(()) => return Ok(Self(path)),
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
                Err(error) => return Err(error),
            }
        }
    }

    fn input(&self, name: &str, doc: &Value) -> Result<PathBuf> {
        let path = self.0.join(name);
        fs::write(&path, serde_json::to_vec(doc)?)?;
        Ok(path)
    }
}

impl Drop for Temp {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn png(samples: &[u8], color: ExtendedColorType) -> Result<String> {
    let mut data = Vec::new();
    PngEncoder::new(&mut data).write_image(samples, 1, 1, color)?;
    Ok(format!("data:image/png;base64,{}", STANDARD.encode(data)))
}

fn document() -> Result<Value> {
    let bytes: Vec<_> = POSITIONS
        .as_flattened()
        .iter()
        .chain(NORMAL.as_flattened())
        .chain(TANGENT.as_flattened())
        .chain(UV.as_flattened())
        .flat_map(|v| v.to_le_bytes())
        .collect();
    let rgba16 = [0x0123u16, 0x4567, 0x89ab, 0xcdef]
        .map(u16::to_ne_bytes)
        .concat();
    Ok(json!({
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": bytes.len(), "uri": format!("data:application/octet-stream;base64,{}", STANDARD.encode(bytes))}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 36},
            {"buffer": 0, "byteOffset": 72, "byteLength": 48},
            {"buffer": 0, "byteOffset": 120, "byteLength": 24}
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type":"VEC3", "min":[0,0,0], "max":[1,1,0]},
            {"bufferView": 1, "componentType": 5126, "count": 3, "type":"VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": 3, "type":"VEC4"},
            {"bufferView": 3, "componentType": 5126, "count": 3, "type":"VEC2"}
        ],
        "meshes": [{"primitives": [
            {"attributes": {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "TEXCOORD_0": 3}, "material": 0},
            {"attributes": {"POSITION": 0}}
        ]}],
        "images": [
            {"uri": png(&[18, 52, 86, 120], ExtendedColorType::Rgba8)?},
            {"uri": png(&rgba16, ExtendedColorType::Rgba16)?}
        ],
        "samplers": [{"wrapS": 33071, "wrapT": 33648, "magFilter": 9728, "minFilter": 9987}],
        "textures": [{"source": 0, "sampler": 0}, {"source": 1}, {"source": 0}],
        "materials": [{
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.25, 0.5, 0.75, 0.875], "metallicFactor": 0.125, "roughnessFactor": 0.25,
                "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 1}
            },
            "emissiveFactor": [0.375, 0.5, 0.625],
            "normalTexture": {"index": 1, "scale": 1.25},
            "occlusionTexture": {"index": 2, "strength": 0.75},
            "alphaCutoff": 0.625, "alphaMode": "MASK", "doubleSided": true
        }, {"alphaMode": "BLEND"}],
        "cameras": [
            {"type":"perspective","perspective":{"yfov":1.25,"znear":0.125}},
            {"type":"orthographic","orthographic":{"xmag":2,"ymag":3,"znear":0,"zfar":8}}
        ],
        "nodes": [
            {"mesh": 0},
            {"children": [2], "translation": [5, 2, -2], "camera": 0},
            {"mesh": 0, "scale": [-2, 3, 1], "camera": 1}
        ],
        "scenes": [{"nodes": [0, 1]}], "scene": 0
    }))
}

#[derive(Debug)]
struct Bytes<'a>(&'a [u8]);

impl Bytes<'_> {
    fn take<const N: usize>(&mut self) -> [u8; N] {
        let (head, tail) = self.0.split_at(N);
        self.0 = tail;
        head.try_into().unwrap()
    }
    fn words<const N: usize>(&mut self) -> [u32; N] {
        std::array::from_fn(|_| u32::from_le_bytes(self.take()))
    }
    fn floats<const N: usize>(&mut self) -> [f32; N] {
        self.words().map(f32::from_bits)
    }
    fn object(&mut self) -> u64 {
        u64::from_le_bytes(self.take())
    }
}

#[test]
fn exact_layout_is_deterministic_and_preserves_instance_overrides() -> Result<()> {
    let temp = Temp::new()?;
    let fixture = temp.input("source.gltf", &document()?)?;
    let mut scene = Scene::load(&fixture)?;
    scene.edit(|doc| {
        let node = doc.node_mut(3)?;
        node.overrides.insert(1, 1);
        node.overrides.insert(0, 1);
        Ok(())
    })?;
    let mut first = Vec::new();
    let mut second = Vec::new();
    packet::write(&scene, &mut first)?;
    packet::write(&scene, &mut second)?;
    assert_eq!(first, second);
    let mut bytes = Bytes(&first);
    assert_eq!(&bytes.take::<8>(), b"RAYSCENE");
    assert_eq!(bytes.words(), [1, 1, 2, 2, 2, 2]);
    assert_eq!(bytes.words(), [6, 2, 2]);
    for position in POSITIONS.into_iter().cycle().take(6) {
        assert_eq!(bytes.floats(), position);
    }
    assert_eq!(bytes.words(), [0, 1, 2, 3, 4, 5]);
    assert_eq!(bytes.words(), [3, 1, 0, 7]);
    for normal in NORMAL {
        assert_eq!(bytes.floats(), normal);
    }
    for tangent in TANGENT {
        assert_eq!(bytes.floats(), tangent);
    }
    for uv in UV {
        assert_eq!(bytes.floats(), uv);
    }
    assert_eq!(bytes.words(), [3, 1, u32::MAX, 0]);
    assert_eq!(bytes.object(), 1);
    assert_eq!(bytes.words(), [0]);
    assert_eq!(bytes.floats(), IDENTITY);
    assert_eq!(bytes.words(), [0]);
    assert_eq!(bytes.object(), 3);
    assert_eq!(bytes.words(), [0]);
    assert_eq!(bytes.floats(), WORLD);
    assert_eq!(bytes.words(), [2, 0, 1, 1, 1]);

    assert_eq!(
        bytes.floats(),
        [
            0.25, 0.5, 0.75, 0.875, 0.125, 0.25, 0.375, 0.5, 0.625, 1.25, 0.75, 0.625
        ]
    );
    assert_eq!(bytes.words(), [1, 1]);
    assert_eq!(bytes.words(), [0, 33071, 33648, 9728, 9987]);
    assert_eq!(bytes.words(), [1, 10497, 10497, 0, 0]);
    assert_eq!(bytes.words(), [u32::MAX]);
    assert_eq!(bytes.words(), [1, 10497, 10497, 0, 0]);
    assert_eq!(bytes.words(), [0, 10497, 10497, 0, 0]);
    assert_eq!(
        bytes.floats(),
        [1., 1., 1., 1., 1., 1., 0., 0., 0., 1., 1., 0.5]
    );
    assert_eq!(bytes.words(), [2, 0]);
    assert_eq!(bytes.words(), [u32::MAX; 5]);

    assert_eq!(bytes.words(), [1, 1, 8]);
    assert_eq!(bytes.take(), [18, 52, 86, 120]);
    assert_eq!(bytes.words(), [1, 1, 16]);
    assert_eq!(
        bytes.take(),
        [0x23, 0x01, 0x67, 0x45, 0xab, 0x89, 0xef, 0xcd]
    );

    assert_eq!(bytes.object(), 2);
    let mut camera_world = IDENTITY;
    camera_world[3] = 5.;
    camera_world[7] = 2.;
    camera_world[11] = -2.;
    assert_eq!(bytes.floats(), camera_world);
    assert_eq!(bytes.words(), [0]);
    assert_eq!(bytes.floats(), [1.25, 0., 0.125, 0.]);
    assert_eq!(bytes.object(), 3);
    assert_eq!(bytes.floats(), WORLD);
    assert_eq!(bytes.words(), [1]);
    assert_eq!(bytes.floats(), [2., 3., 0., 8.]);
    assert!(bytes.0.is_empty());
    Ok(())
}

#[test]
fn invalid_camera_edits_leave_the_scene_packet_unchanged() -> Result<()> {
    let temp = Temp::new()?;
    let fixture = temp.input("source.gltf", &document()?)?;
    let mut scene = Scene::load(&fixture)?;
    let mut before = Vec::new();
    packet::write(&scene, &mut before)?;

    for (yfov, aspect, near, far) in [
        (1.25, Some(0.0), 0.125, None),
        (1.25, None, 0.0, None),
        (f32::NAN, None, 0.125, None),
        (1.25, None, 0.125, Some(0.125)),
    ] {
        let error = scene
            .edit(|doc| {
                doc.node_mut(2)?.camera = Some(Camera::Perspective {
                    yfov,
                    aspect,
                    near,
                    far,
                });
                Ok(())
            })
            .expect_err("invalid perspective camera was published");
        assert!(format!("{error:#}").contains("invalid perspective"));
    }

    let error = scene
        .edit(|doc| {
            doc.node_mut(3)?.camera = Some(Camera::Orthographic {
                xmag: -1.0,
                ymag: 3.0,
                near: 0.0,
                far: 8.0,
            });
            Ok(())
        })
        .expect_err("invalid orthographic camera was published");
    assert!(format!("{error:#}").contains("invalid orthographic"));
    let mut after = Vec::new();
    packet::write(&scene, &mut after)?;
    assert_eq!(after, before);
    Ok(())
}

#[test]
fn singular_and_unrepresentable_transform_edits_leave_the_scene_packet_unchanged() -> Result<()> {
    let temp = Temp::new()?;
    let fixture = temp.input("source.gltf", &document()?)?;
    let mut scene = Scene::load(&fixture)?;
    let mut before = Vec::new();
    packet::write(&scene, &mut before)?;

    for columns in [
        // Identical first two rows have determinant zero, even when a float
        // cofactor expansion rounds one intermediate term differently.
        [
            [1.0, 1.0, 0.0, 0.0],
            [1.0, 1.0, 2_f32.powi(-26), 0.0],
            [1.0, 1.0, 1.0, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ],
        // Nonzero determinant, but rows 0 and 1 are too close to parallel.
        [
            [1.0, 1.0, 0.0, 0.0],
            [1.0, 1.0, 1.0, 0.0],
            [0.0, 1e-13, 0.0, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ],
    ] {
        let transform = glam::Mat4::from_cols_array_2d(&columns);
        let error = scene
            .edit(|doc| {
                doc.node_mut(1)?.local = transform;
                Ok(())
            })
            .expect_err("singular transform was published");
        assert!(format!("{error:#}").contains("singular"));
    }

    // All rows are independent, but the determinant cannot be stored as f32.
    for scale in [1e-20, 1e20] {
        let transform = glam::Mat4::from_cols_array_2d(&[
            [scale, 0.0, 0.0, 0.0],
            [0.0, scale, 0.0, 0.0],
            [0.0, 0.0, scale, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ]);
        let error = scene
            .edit(|doc| {
                doc.node_mut(1)?.local = transform;
                Ok(())
            })
            .expect_err("unrepresentable transform determinant was published");
        assert!(format!("{error:#}").contains("singular"));
    }
    let mut after = Vec::new();
    packet::write(&scene, &mut after)?;
    assert_eq!(after, before);
    Ok(())
}

fn compile(input: &Path, output: &Path) -> io::Result<Output> {
    Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg("compile")
        .arg(input)
        .arg(output)
        .output()
}

fn compile_editor(input: &Path, output: &Path, deps: Option<&Path>) -> io::Result<Output> {
    Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg("compile-editor")
        .arg(input)
        .arg(output)
        .args(deps)
        .output()
}

fn verify_deps(args: &[&Path]) -> io::Result<Output> {
    Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg("verify-deps")
        .args(args)
        .output()
}

fn expected_deps(entries: &[(&str, &[u8])]) -> Vec<u8> {
    let mut bytes = b"PNDEPS01".to_vec();
    bytes.extend_from_slice(&(entries.len() as u32).to_le_bytes());
    for (path, data) in entries {
        bytes.extend_from_slice(&(path.len() as u32).to_le_bytes());
        bytes.extend_from_slice(path.as_bytes());
        bytes.extend_from_slice(&Sha256::digest(data));
    }
    bytes
}

fn uri_bytes(value: &Value) -> Result<Vec<u8>> {
    Ok(STANDARD.decode(value.as_str().unwrap().split_once(',').unwrap().1)?)
}

#[test]
fn compile_editor_dependencies_embedded_only_keeps_legacy_packet() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("embedded.gltf", &document()?)?;
    let output = temp.0.join("result.rayscene");
    let deps = temp.0.join("result.deps");
    let legacy = temp.0.join("legacy.rayscene");
    let run = compile_editor(&input, &legacy, None)?;
    assert!(run.status.success(), "{run:?}");
    assert!(!deps.exists());
    let run = compile_editor(&input, &output, Some(&deps))?;
    assert!(run.status.success(), "{run:?}");
    assert_eq!(fs::read(output)?, fs::read(legacy)?);
    assert_eq!(fs::read(deps)?, expected_deps(&[("", &fs::read(input)?)]));
    Ok(())
}

#[test]
fn compile_editor_dependencies_external_gltf_and_glb() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    let mut bin = uri_bytes(&doc["buffers"][0]["uri"])?;
    let png = uri_bytes(&doc["images"][0]["uri"])?;
    fs::create_dir(temp.0.join("textures"))?;
    fs::write(temp.0.join("textures/色 map.png"), &png)?;
    doc["images"][0]["uri"] = json!("./textures//./%E8%89%B2%20map.png");
    doc["images"].as_array_mut().unwrap().push(json!({
        "uri": "textures%2F色%20map.png"
    }));

    // GLB with an internal BIN chunk and external textures.
    doc["buffers"][0].as_object_mut().unwrap().remove("uri");
    let mut text = serde_json::to_vec(&doc)?;
    text.resize(text.len().next_multiple_of(4), b' ');
    let mut glb = b"glTF".to_vec();
    for word in [
        2,
        28 + text.len() as u32 + bin.len() as u32,
        text.len() as u32,
    ] {
        glb.extend_from_slice(&word.to_le_bytes());
    }
    glb.extend_from_slice(b"JSON");
    glb.extend_from_slice(&text);
    glb.extend_from_slice(&(bin.len() as u32).to_le_bytes());
    glb.extend_from_slice(b"BIN\0");
    glb.extend_from_slice(&bin);
    let input = temp.0.join("source.glb");
    fs::write(&input, &glb)?;
    let run = compile_editor(
        &input,
        &temp.0.join("glb.rayscene"),
        Some(&temp.0.join("glb.deps")),
    )?;
    assert!(run.status.success(), "{run:?}");
    assert_eq!(
        fs::read(temp.0.join("glb.deps"))?,
        expected_deps(&[("", &glb), ("textures/色 map.png", &png)])
    );

    // A glTF external buffer file is hashed in full, before buffer truncation.
    bin.extend_from_slice(b"trailing bytes");
    fs::write(temp.0.join("z mesh.bin"), &bin)?;
    doc["buffers"][0]["uri"] = json!(".%2Fz%20mesh.bin");
    let input = temp.input("source.gltf", &doc)?;
    let run = compile_editor(
        &input,
        &temp.0.join("gltf.rayscene"),
        Some(&temp.0.join("gltf.deps")),
    )?;
    assert!(run.status.success(), "{run:?}");
    assert_eq!(
        fs::read(temp.0.join("gltf.deps"))?,
        expected_deps(&[
            ("", &fs::read(input)?),
            ("textures/色 map.png", &png),
            ("z mesh.bin", &bin),
        ])
    );
    Ok(())
}

#[test]
fn compile_editor_glb_ignores_unused_bin_with_external_buffer() -> Result<()> {
    fn container(doc: &Value) -> Result<Vec<u8>> {
        const EXTENSION_SIZE: usize = (1 << 20) + 4;
        let mut text = serde_json::to_vec(doc)?;
        text.resize(text.len().next_multiple_of(4), b' ');
        let mut glb = b"glTF".to_vec();
        for word in [
            2,
            u32::try_from(12 + 8 + text.len() + 8 + 4 + 8 + EXTENSION_SIZE)?,
            u32::try_from(text.len())?,
        ] {
            glb.extend_from_slice(&word.to_le_bytes());
        }
        glb.extend_from_slice(b"JSON");
        glb.extend_from_slice(&text);
        glb.extend_from_slice(&4_u32.to_le_bytes());
        glb.extend_from_slice(b"BIN\0");
        glb.extend_from_slice(b"junk");
        glb.extend_from_slice(&u32::try_from(EXTENSION_SIZE)?.to_le_bytes());
        glb.extend_from_slice(b"TEST");
        glb.resize(glb.len() + EXTENSION_SIZE, 0xcc);
        Ok(glb)
    }

    let temp = Temp::new()?;
    let mut doc = document()?;
    let external = uri_bytes(&doc["buffers"][0]["uri"])?;
    doc["buffers"][0]["uri"] = json!("mesh.bin");
    fs::write(temp.0.join("mesh.bin"), &external)?;
    let glb = container(&doc)?;
    let input = temp.0.join("unused-bin.glb");
    fs::write(&input, &glb)?;
    let output = temp.0.join("glb.rayscene");
    let deps = output.with_extension("deps");
    let run = compile_editor(&input, &output, Some(&deps))?;
    assert!(run.status.success(), "{run:?}");
    assert_eq!(
        fs::read(deps)?,
        expected_deps(&[("", &glb), ("mesh.bin", &external)])
    );

    let gltf = temp.input("reference.gltf", &doc)?;
    let reference = temp.0.join("reference.rayscene");
    let run = compile_editor(&gltf, &reference, None)?;
    assert!(run.status.success(), "{run:?}");
    assert_eq!(fs::read(output)?, fs::read(reference)?);

    // A later implicit BIN is still invalid even though this container has a BIN chunk.
    doc["buffers"]
        .as_array_mut()
        .unwrap()
        .push(json!({"byteLength": 4}));
    fs::write(&input, container(&doc)?)?;
    let invalid = temp.0.join("invalid.rayscene");
    let run = compile_editor(&input, &invalid, None)?;
    assert!(!run.status.success(), "{run:?}");
    assert!(String::from_utf8_lossy(&run.stderr).contains("buffer 1: BIN must be first"));
    assert!(!invalid.exists());
    Ok(())
}

#[test]
fn compile_editor_dependencies_never_overwrite_and_rollback_new_packet() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let original = fs::read(&input)?;
    let output = temp.0.join("result.rayscene");
    let deps = temp.0.join("result.deps");
    fs::write(&deps, b"existing deps")?;
    assert!(
        !compile_editor(&input, &output, Some(&deps))?
            .status
            .success()
    );
    assert!(!output.exists());
    assert_eq!(fs::read(&deps)?, b"existing deps");
    assert!(
        !compile_editor(&input, &output, Some(&input))?
            .status
            .success()
    );
    assert_eq!(fs::read(&input)?, original);
    assert!(!output.exists());
    assert!(
        !compile_editor(&input, &output, Some(&output))?
            .status
            .success()
    );
    assert!(!output.exists());

    fs::write(&output, b"existing packet")?;
    let unused = temp.0.join("unused.deps");
    assert!(
        !compile_editor(&input, &output, Some(&unused))?
            .status
            .success()
    );
    assert_eq!(fs::read(output)?, b"existing packet");
    assert!(!unused.exists());
    Ok(())
}

#[test]
fn cli_keeps_inspection_and_never_overwrites_target_or_input() -> Result<()> {
    let temp = Temp::new()?;
    // A glTF document need not have a glTF filename. This also exercises the
    // same-path guard with a valid .rayscene output extension.
    let input = temp.input("source.rayscene", &document()?)?;
    let original = fs::read(&input)?;
    let output = temp.0.join("result.rayscene");

    let inspect = Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg(&input)
        .output()?;
    assert!(inspect.status.success(), "{:?}", inspect);
    let report: Value = serde_json::from_slice(&inspect.stdout)?;
    assert_eq!(report["instances"].as_array().unwrap().len(), 2);

    let run = compile(&input, &output)?;
    assert!(run.status.success(), "{:?}", run);
    let mut expected = Vec::new();
    packet::write(&Scene::load(&input)?, &mut expected)?;
    assert_eq!(fs::read(&output)?, expected);
    fs::write(&output, b"do not replace")?;
    assert!(!compile(&input, &output)?.status.success());
    assert_eq!(fs::read(&output)?, b"do not replace");
    assert!(!compile(&input, &input)?.status.success());
    assert_eq!(fs::read(&input)?, original);
    Ok(())
}

#[test]
fn verify_deps_matches_compile_editor_and_detects_external_changes() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    let mut bin = uri_bytes(&doc["buffers"][0]["uri"])?;
    let mesh = temp.0.join("mesh data.bin");
    fs::write(&mesh, &bin)?;
    doc["buffers"][0]["uri"] = json!("mesh%20data.bin");
    let input = temp.input("source.gltf", &doc)?;
    let packet = temp.0.join("result.rayscene");
    let deps = temp.0.join("result.deps");
    let run = compile_editor(&input, &packet, Some(&deps))?;
    assert!(run.status.success(), "{run:?}");
    let original = fs::read(&deps)?;

    let run = verify_deps(&[&input, &deps])?;
    assert!(run.status.success(), "{run:?}");
    assert!(String::from_utf8_lossy(&run.stdout).contains("matches current import"));

    // Change a position without changing the buffer length or invalidating the scene.
    bin[..4].copy_from_slice(&0.25_f32.to_le_bytes());
    fs::write(&mesh, &bin)?;
    let run = verify_deps(&[&input, &deps])?;
    assert!(!run.status.success(), "{run:?}");
    assert!(String::from_utf8_lossy(&run.stderr).contains("does not match current import"));
    assert_eq!(fs::read(&deps)?, original);
    assert_eq!(fs::read(mesh)?, bin);
    Ok(())
}

#[test]
fn verify_deps_rejects_corrupt_truncated_and_extended_manifests() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let source = fs::read(&input)?;
    let deps = temp.0.join("result.deps");
    let valid = expected_deps(&[("", &source)]);
    let truncated = &valid[..valid.len() - 1];
    let mut corrupt = valid.clone();
    *corrupt.last_mut().unwrap() ^= 1;
    let mut extended = valid.clone();
    extended.push(0);
    let unexpected_path = expected_deps(&[("", &source), ("../missing.bin", b"unused")]);

    for bytes in [&corrupt, truncated, &extended, &unexpected_path] {
        fs::write(&deps, bytes)?;
        let run = verify_deps(&[&input, &deps])?;
        assert!(!run.status.success(), "{run:?}");
        assert!(String::from_utf8_lossy(&run.stderr).contains("does not match current import"));
        assert_eq!(fs::read(&deps)?, bytes);
    }
    Ok(())
}

#[test]
fn verify_deps_reports_missing_files_and_invalid_arguments() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let deps = temp.0.join("missing.deps");
    let run = verify_deps(&[&input, &deps])?;
    assert!(!run.status.success(), "{run:?}");
    assert!(String::from_utf8_lossy(&run.stderr).contains("open dependency manifest"));

    let missing_input = temp.0.join("missing.gltf");
    let run = verify_deps(&[&missing_input, &deps])?;
    assert!(!run.status.success(), "{run:?}");
    assert!(String::from_utf8_lossy(&run.stderr).contains("import"));

    for args in [&[input.as_path()][..], &[&input, &deps, &deps]] {
        let run = verify_deps(args)?;
        assert!(!run.status.success(), "{run:?}");
        assert!(String::from_utf8_lossy(&run.stderr).contains("verify-deps INPUT MANIFEST"));
    }
    Ok(())
}

#[test]
fn uncached_import_errors_check_asset_parent_before_reading() -> Result<()> {
    let cwd = std::env::current_dir()?.canonicalize()?;
    let root = cwd.ancestors().last().unwrap();
    let temp = Temp::new()?;
    let output = temp.0.join("result.rayscene");
    let deps = output.with_extension("deps");
    let run = compile_editor(root, &output, Some(&deps))?;
    let stderr = String::from_utf8_lossy(&run.stderr);
    assert!(!run.status.success(), "{run:?}");
    assert!(stderr.contains("asset has no parent directory"), "{stderr}");
    assert!(!output.exists());
    assert!(!deps.exists());
    Ok(())
}

#[cfg(windows)]
#[test]
fn uncached_import_errors_keep_read_context_when_open_is_denied() -> Result<()> {
    use std::os::windows::fs::OpenOptionsExt;

    let temp = Temp::new()?;
    let input = temp.input("locked.gltf", &document()?)?;
    let resolved = input.canonicalize()?;
    // Deny data reads even though canonicalization and metadata still work.
    let _lock = fs::OpenOptions::new()
        .read(true)
        .share_mode(0)
        .open(&input)?;
    let output = temp.0.join("result.rayscene");
    let run = compile(&input, &output)?;
    let stderr = String::from_utf8_lossy(&run.stderr);
    assert!(!run.status.success(), "{run:?}");
    assert!(
        stderr.contains(&format!("read {}", resolved.display())),
        "{stderr}"
    );
    assert!(!output.exists());
    Ok(())
}

fn cached_compile(input: &Path, output: &Path, deps: &Path, cache: &Path) -> Command {
    let mut command = Command::new(env!("CARGO_BIN_EXE_peanut-assets"));
    command
        .arg("compile-editor")
        .arg(input)
        .arg(output)
        .arg(deps)
        .arg("--cache-dir")
        .arg(cache);
    command
}

fn cache_message(run: &Output, message: &str) {
    assert!(
        String::from_utf8_lossy(&run.stderr).contains(message),
        "{run:?}"
    );
}

#[test]
fn compile_editor_cache_matches_uncached_and_misses_on_source_change() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    let input = temp.input("source.gltf", &doc)?;
    let dir = temp.0.join("local cache");
    let reference = temp.0.join("uncached.rayscene");
    let reference_deps = reference.with_extension("deps");
    let run = compile_editor(&input, &reference, Some(&reference_deps))?;
    assert!(run.status.success(), "{run:?}");
    let expected = fs::read(&reference)?;
    let expected_deps = fs::read(&reference_deps)?;

    for (name, message) in [("cold", "cache miss"), ("hot", "cache hit")] {
        let output = temp.0.join(name).with_extension("rayscene");
        let deps = output.with_extension("deps");
        let run = cached_compile(&input, &output, &deps, &dir).output()?;
        assert!(run.status.success(), "{run:?}");
        cache_message(&run, message);
        assert_eq!(fs::read(output)?, expected);
        assert_eq!(fs::read(deps)?, expected_deps);
    }

    doc["materials"][0]["pbrMetallicRoughness"]["baseColorFactor"][0] = json!(0.75);
    temp.input("source.gltf", &doc)?;
    let output = temp.0.join("changed.rayscene");
    let deps = output.with_extension("deps");
    let run = cached_compile(&input, &output, &deps, &dir).output()?;
    assert!(run.status.success(), "{run:?}");
    cache_message(&run, "cache miss");
    assert_ne!(fs::read(output)?, expected);
    assert_ne!(fs::read(deps)?, expected_deps);
    Ok(())
}

#[test]
fn compile_editor_cache_bypasses_external_dependencies() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    let mut bin = uri_bytes(&doc["buffers"][0]["uri"])?;
    doc["buffers"][0]["uri"] = json!("mesh%20data.bin");
    let input = temp.input("source.gltf", &doc)?;
    let mesh = temp.0.join("mesh data.bin");
    let dir = temp.0.join("cache");

    let mut previous = None;
    for (name, position) in [("first", 0.0_f32), ("second", 0.25)] {
        bin[..4].copy_from_slice(&position.to_le_bytes());
        fs::write(&mesh, &bin)?;
        let output = temp.0.join(name).with_extension("rayscene");
        let deps = output.with_extension("deps");
        let run = cached_compile(&input, &output, &deps, &dir).output()?;
        assert!(run.status.success(), "{run:?}");
        cache_message(&run, "cache bypass: external dependencies");
        assert!(!dir.exists());
        let bytes = fs::read(output)?;
        if let Some(previous) = previous {
            assert_ne!(bytes, previous);
        }
        previous = Some(bytes);
        assert_eq!(
            fs::read(deps)?,
            expected_deps(&[("", &fs::read(&input)?), ("mesh data.bin", &bin)])
        );
    }
    Ok(())
}

#[test]
fn editor_cache_rechecks_external_texture_after_replacement_and_damage() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    doc["images"][0]["uri"] = json!("albedo.png");
    let input = temp.input("source.gltf", &doc)?;
    let texture = temp.0.join("albedo.png");
    let dir = temp.0.join("cache");
    let mut previous = None;
    for (name, red) in [("initial", 17), ("replaced", 200)] {
        let bytes = uri_bytes(&json!(png(&[red, 52, 86, 255], ExtendedColorType::Rgba8)?))?;
        fs::write(&texture, &bytes)?;
        let output = temp.0.join(name).with_extension("rayscene");
        let deps = output.with_extension("deps");
        let run = cached_compile(&input, &output, &deps, &dir).output()?;
        assert!(run.status.success(), "{run:?}");
        cache_message(&run, "cache bypass: external dependencies");
        assert_eq!(
            fs::read(deps)?,
            expected_deps(&[("", &fs::read(&input)?), ("albedo.png", &bytes)])
        );
        let packet = fs::read(output)?;
        if let Some(old) = previous {
            assert_ne!(packet, old);
        }
        previous = Some(packet);
    }

    fs::write(texture, b"broken")?;
    let output = temp.0.join("damaged.rayscene");
    let deps = output.with_extension("deps");
    let run = cached_compile(&input, &output, &deps, &dir).output()?;
    assert!(!run.status.success());
    cache_message(&run, "image 0");
    assert!(!output.exists() && !deps.exists() && !dir.exists());
    Ok(())
}

#[test]
fn compile_editor_cache_rejects_corruption_and_recompiles() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let dir = temp.0.join("cache");
    let cold = temp.0.join("cold.rayscene");
    let cold_deps = cold.with_extension("deps");
    let run = cached_compile(&input, &cold, &cold_deps, &dir).output()?;
    assert!(run.status.success(), "{run:?}");
    let slot = fs::read_dir(&dir)?.next().unwrap()?.path();
    let valid = fs::read(&slot)?;
    let truncated = &valid[..valid.len() - 1];
    let mut corrupt = valid.clone();
    *corrupt.last_mut().unwrap() ^= 1;
    let mut extended = valid.clone();
    extended.push(0);
    for (i, bytes) in [&corrupt, truncated, &extended].into_iter().enumerate() {
        fs::write(&slot, bytes)?;
        let output = temp.0.join(format!("repair-{i}.rayscene"));
        let deps = output.with_extension("deps");
        let run = cached_compile(&input, &output, &deps, &dir).output()?;
        assert!(run.status.success(), "{run:?}");
        cache_message(&run, "cache entry rejected");
        assert_eq!(fs::read(output)?, fs::read(&cold)?);
        assert_eq!(fs::read(deps)?, fs::read(&cold_deps)?);
    }
    Ok(())
}

#[test]
fn compile_editor_cache_keeps_output_checks_and_requires_a_manifest() -> Result<()> {
    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let dir = temp.0.join("cache");
    let output = temp.0.join("result.rayscene");
    let deps = output.with_extension("deps");

    let run = Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg("compile-editor")
        .arg(&input)
        .arg(&output)
        .arg("--cache-dir")
        .arg(&dir)
        .output()?;
    assert!(!run.status.success(), "{run:?}");
    cache_message(&run, "usage:");
    assert!(!output.exists());
    assert!(!dir.exists());

    fs::write(&deps, b"preexisting manifest")?;
    let run = cached_compile(&input, &output, &deps, &dir).output()?;
    assert!(!run.status.success(), "{run:?}");
    assert!(!output.exists());
    assert!(!dir.exists());
    assert_eq!(fs::read(&deps)?, b"preexisting manifest");

    let cold = temp.0.join("cold.rayscene");
    let run = cached_compile(&input, &cold, &cold.with_extension("deps"), &dir).output()?;
    assert!(run.status.success(), "{run:?}");
    let run = cached_compile(&input, &output, &deps, &dir).output()?;
    assert!(!run.status.success(), "{run:?}");
    cache_message(&run, "cache hit");
    assert!(!output.exists());
    assert_eq!(fs::read(&deps)?, b"preexisting manifest");

    fs::write(&output, b"preexisting packet")?;
    let run = cached_compile(&input, &output, &deps, &dir).output()?;
    assert!(!run.status.success(), "{run:?}");
    assert_eq!(fs::read(output)?, b"preexisting packet");
    assert_eq!(fs::read(deps)?, b"preexisting manifest");
    Ok(())
}

#[test]
fn compile_editor_cache_concurrent_publication_leaves_one_usable_entry() -> Result<()> {
    use std::process::Stdio;

    let temp = Temp::new()?;
    let input = temp.input("source.gltf", &document()?)?;
    let dir = temp.0.join("cache");
    let (a, b) = (temp.0.join("a.rayscene"), temp.0.join("b.rayscene"));
    let (ad, bd) = (a.with_extension("deps"), b.with_extension("deps"));
    let first = cached_compile(&input, &a, &ad, &dir)
        .stderr(Stdio::piped())
        .spawn()?;
    let second = cached_compile(&input, &b, &bd, &dir)
        .stderr(Stdio::piped())
        .spawn()?;
    for process in [first, second] {
        let run = process.wait_with_output()?;
        assert!(run.status.success(), "{run:?}");
    }
    assert_eq!(fs::read(&a)?, fs::read(&b)?);
    assert_eq!(fs::read(&ad)?, fs::read(&bd)?);
    let entries = fs::read_dir(&dir)?.collect::<io::Result<Vec<_>>>()?;
    assert_eq!(entries.len(), 1);
    assert_eq!(entries[0].path().extension().unwrap(), "pncache");

    let hot = temp.0.join("hot.rayscene");
    let hot_deps = hot.with_extension("deps");
    let run = cached_compile(&input, &hot, &hot_deps, &dir).output()?;
    assert!(run.status.success(), "{run:?}");
    cache_message(&run, "cache hit");
    assert_eq!(fs::read(hot)?, fs::read(a)?);
    assert_eq!(fs::read(hot_deps)?, fs::read(ad)?);
    Ok(())
}

#[test]
fn count_limit_precedes_writes_and_cli_cleans_failed_output() -> Result<()> {
    let temp = Temp::new()?;
    let mut doc = document()?;
    doc["materials"]
        .as_array_mut()
        .unwrap()
        .resize(65_537, json!({}));
    let source = temp.input("over-limit.gltf", &doc)?;
    let scene = Scene::load(&source)?;
    let mut bytes = Vec::new();
    let error = packet::write(&scene, &mut bytes).unwrap_err();
    assert!(error.to_string().contains("materials count"));
    assert!(bytes.is_empty());

    let output = temp.0.join("unfinished.rayscene");
    let run = compile(&source, &output)?;
    assert!(!run.status.success());
    assert!(String::from_utf8_lossy(&run.stderr).contains("materials count"));
    assert!(!output.exists());
    Ok(())
}

#[test]
fn writer_error_is_returned() -> Result<()> {
    struct Broken;
    impl Write for Broken {
        fn write(&mut self, _: &[u8]) -> io::Result<usize> {
            Err(io::Error::other("injected error"))
        }
        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    let temp = Temp::new()?;
    let source = temp.input("source.gltf", &document()?)?;
    let error = packet::write(&Scene::load(&source)?, Broken).unwrap_err();
    assert_eq!(error.to_string(), "injected error");
    Ok(())
}
