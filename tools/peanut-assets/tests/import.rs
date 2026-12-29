use std::{fs, path::PathBuf, process::Command};

use anyhow::Result;
use base64::{Engine, engine::general_purpose::STANDARD};
use glam::{Mat4, Vec3};
use peanut_assets::scene::{Camera, Scene};
use serde_json::{Value, json};

struct Fixture(PathBuf);

impl Fixture {
    fn new(name: &str) -> Self {
        let dir = std::env::temp_dir().join(format!("peanut-{name}-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let fixture = Self(dir);
        let python = if cfg!(windows) { "python" } else { "python3" };
        let result = Command::new(python)
            .args(["-B", "../../test/fixtures/instanced-scene/generate.py"])
            .arg(&fixture.0)
            .output()
            .unwrap();
        assert!(
            result.status.success(),
            "{}",
            String::from_utf8_lossy(&result.stderr)
        );
        fixture
    }

    fn glb(&self) -> PathBuf {
        self.0.join("double_instance.glb")
    }

    fn external(&self) -> Result<Value> {
        let bytes = fs::read(self.glb())?;
        let glb = gltf::binary::Glb::from_slice(&bytes)?;
        let mut doc: Value = serde_json::from_slice(&glb.json)?;
        let data = glb.bin.unwrap();
        fs::write(self.0.join("mesh data.bin"), &data)?;
        doc["buffers"][0]["uri"] = json!("mesh%20data.bin");
        for i in 0..2 {
            let view =
                &doc["bufferViews"][doc["images"][i]["bufferView"].as_u64().unwrap() as usize];
            let start = view["byteOffset"].as_u64().unwrap() as usize;
            let size = view["byteLength"].as_u64().unwrap() as usize;
            let png = &data[start..start + size];
            let uri = if i == 0 {
                fs::write(self.0.join("color#1.png"), png)?;
                "color%231.png".to_owned()
            } else {
                format!("data:image/png;base64,{}", STANDARD.encode(png))
            };
            doc["images"][i] = json!({"uri":uri});
        }
        Ok(doc)
    }

    fn write(&self, doc: &Value) -> Result<PathBuf> {
        let path = self.0.join("scene.gltf");
        fs::write(&path, serde_json::to_vec(doc)?)?;
        Ok(path)
    }
}

impl Drop for Fixture {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.0).unwrap();
    }
}

fn verify(scene: &Scene) -> Result<()> {
    let expected_json = include_str!("../../../test/fixtures/instanced-scene/expected.json");
    let reference: Value = serde_json::from_str(expected_json)?;
    let expected = &reference["glb"];
    let asset = scene.asset();
    assert_eq!(asset.meshes.len(), 1);
    let mesh = &asset.meshes[0];
    assert_eq!(mesh.min, [0., 0., 0.]);
    assert_eq!(mesh.max, [3., 1., 0.]);
    assert_eq!(mesh.triangles, [[0, 1, 2], [3, 4, 5]]);
    assert_eq!(mesh.primitives.len(), 2);
    for (slot, part) in mesh.primitives.iter().enumerate() {
        assert_eq!(part.material, Some(slot));
        assert_eq!(part.triangles, slot..slot + 1);
        assert_eq!(part.normals.as_ref().unwrap()[0], [0., 0., 1.]);
        assert_eq!(part.tangents.as_ref().unwrap()[0], [1., 0., 0., 1.]);
        assert_eq!(part.uvs.as_ref().unwrap()[2], [0., 1.]);
    }
    assert_eq!(scene.snapshot().instances.len(), 2);
    for (i, instance) in scene.snapshot().instances.iter().enumerate() {
        let want = &expected["instances"][i];
        assert_eq!(instance.object, want["nodeIndex"].as_u64().unwrap() + 1);
        assert_eq!(instance.mesh, 0);
        assert_eq!(instance.mirrored, i == 1);
        assert_eq!(
            instance.world.determinant() as f64,
            want["worldDeterminant"].as_f64().unwrap()
        );
        for (p, part) in mesh.primitives.iter().enumerate() {
            for (j, pos) in mesh.positions[part.vertices.clone()].iter().enumerate() {
                let actual = instance.world.transform_point3(Vec3::from(*pos));
                let xyz: [f32; 3] =
                    serde_json::from_value(want["worldVerticesByPrimitive"][p][j].clone())?;
                assert!(actual.abs_diff_eq(xyz.into(), 1e-6));
            }
        }
    }
    let table = &asset.materials;
    assert_eq!(table.materials.len(), 2);
    assert_eq!(table.images.len(), 2);
    assert_eq!(table.materials[1].base_color, [0.25, 0.5, 0.75, 1.]);
    let color = table.materials[0].base_color_texture.unwrap();
    let normal = table.materials[0].normal_texture.unwrap();
    assert!((table.texel(&color, 0, 0)?[0] - 0.2158605).abs() < 1e-6);
    assert_eq!(table.texel(&color, 0, 1)?, [0., 1., 0., 1.]);
    let sample = table.texel(&normal, 1, 0)?;
    assert!((sample[0] * 2. - 1. - 0.6).abs() < 1e-6);
    assert!((sample[2] - 230. / 255.).abs() < 1e-6);
    Ok(())
}

#[test]
fn glb_external_and_data_uris_match_reference() -> Result<()> {
    let fixture = Fixture::new("formats");
    verify(&Scene::load(&fixture.glb())?)?;
    let mut external = fixture.external()?;
    external["cameras"] = json!([{"type":"perspective","perspective":{"yfov":1.2,"znear":0.01}}]);
    external["nodes"][1]["camera"] = json!(0);
    let path = fixture.write(&external)?;
    let scene = Scene::load(&path)?;
    verify(&scene)?;
    assert!(matches!(
        scene.document().nodes()[&2].camera,
        Some(Camera::Perspective { .. })
    ));
    let result = Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg(path)
        .output()?;
    assert!(result.status.success());
    let summary: Value = serde_json::from_slice(&result.stdout)?;
    assert_eq!(summary["instances"][1]["mirrored"], true);
    assert_eq!(
        summary["instances"][1]["objectToWorld"][0],
        json!([-2.0, 0.0, 0.0, 5.0])
    );
    Ok(())
}

#[test]
fn edits_publish_atomically_and_preserve_shared_geometry() -> Result<()> {
    let fixture = Fixture::new("edits");
    let mut scene = Scene::load(&fixture.glb())?;
    let copy = scene.edit(|doc| {
        let copy = doc.duplicate(3)?;
        let node = doc.node_mut(copy)?;
        node.overrides.insert(0, 1);
        node.local = Mat4::from_translation(Vec3::X);
        Ok(copy)
    })?;
    assert_eq!(copy, 4);
    assert_eq!(scene.asset().meshes.len(), 1);
    let instances = &scene.snapshot().instances;
    assert_eq!(instances.len(), 3);
    assert!(instances[1].overrides.is_empty());
    assert_eq!(instances[2].overrides[&0], 1);
    assert_eq!(
        instances[2].world.transform_point3(Vec3::ZERO),
        Vec3::new(1., 2., 0.)
    );
    for parent in [3, 99] {
        assert!(
            scene
                .edit(|doc| {
                    doc.duplicate(1)?;
                    doc.node_mut(2)?.parent = Some(parent);
                    Ok(())
                })
                .is_err()
        );
    }
    assert!(
        scene
            .edit(|doc| {
                doc.node_mut(copy)?.overrides.insert(0, 77);
                Ok(())
            })
            .is_err()
    );
    assert_eq!(scene.snapshot().instances[2].overrides[&0], 1);
    assert_eq!(scene.document().nodes()[&2].parent, None);
    assert_eq!(scene.edit(|doc| doc.duplicate(1))?, 5);
    Ok(())
}

#[test]
fn only_local_matrices_must_be_decomposable() -> Result<()> {
    let fixture = Fixture::new("transforms");
    let mut scene = Scene::load(&fixture.glb())?;
    let mut doc = fixture.external()?;
    let shear = json!([1, 0, 0, 0, 0.5, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
    doc["nodes"][0]["matrix"] = shear.clone();
    let err = scene.replace(&fixture.write(&doc)?).unwrap_err();
    assert!(format!("{err:#}").contains("shear"));
    verify(&scene)?;
    doc["nodes"][0]["matrix"] = json!(Mat4::IDENTITY.to_cols_array());
    doc["nodes"]
        .as_array_mut()
        .unwrap()
        .push(json!({"matrix":shear}));
    assert!(scene.replace(&fixture.write(&doc)?).is_err());
    verify(&scene)?;
    doc["nodes"].as_array_mut().unwrap().pop();
    doc["nodes"][1]["scale"] = json!([2, 1, 1]);
    doc["nodes"][2]["rotation"] = json!([0, 0, 0.38268343, 0.92387953]);
    scene.replace(&fixture.write(&doc)?)?;
    let world = scene.snapshot().worlds[&3];
    assert!(world.x_axis.dot(world.y_axis).abs() > 0.1);
    Ok(())
}

#[test]
fn textured_overrides_require_uvs_without_affecting_untextured_primitives() -> Result<()> {
    let fixture = Fixture::new("uv");
    let mut doc = fixture.external()?;
    doc["meshes"][0]["primitives"][1]["attributes"]
        .as_object_mut()
        .unwrap()
        .remove("TEXCOORD_0");
    let mut scene = Scene::load(&fixture.write(&doc)?)?;
    assert!(!scene.asset().warnings.is_empty());
    assert!(
        scene
            .edit(|draft| {
                draft.node_mut(1)?.overrides.insert(1, 0);
                Ok(())
            })
            .is_err()
    );
    assert!(scene.document().nodes()[&1].overrides.is_empty());
    doc["meshes"][0]["primitives"][1]["material"] = json!(0);
    assert!(scene.replace(&fixture.write(&doc)?).is_err());
    Ok(())
}

#[test]
fn damaged_vertex_directions_do_not_replace_valid_assets() -> Result<()> {
    let fixture = Fixture::new("directions");
    let mut scene = Scene::load(&fixture.glb())?;
    let doc = fixture.external()?;
    let path = fixture.write(&doc)?;
    let file = fixture.0.join("mesh data.bin");
    let data = fs::read(&file)?;
    for semantic in ["NORMAL", "TANGENT"] {
        let index = doc["meshes"][0]["primitives"][0]["attributes"][semantic]
            .as_u64()
            .unwrap();
        let accessor = &doc["accessors"][index as usize];
        let view = accessor["bufferView"].as_u64().unwrap();
        let offset = doc["bufferViews"][view as usize]["byteOffset"]
            .as_u64()
            .unwrap()
            + accessor["byteOffset"].as_u64().unwrap_or(0);
        let mut damaged = data.clone();
        damaged[offset as usize..][..12].fill(0);
        fs::write(&file, damaged)?;
        let err = scene.replace(&path).unwrap_err();
        assert!(format!("{err:#}").contains(semantic), "{err:#}");
        verify(&scene)?;
    }
    Ok(())
}

#[test]
fn rejects_invalid_glb_chunks_even_when_total_length_matches() -> Result<()> {
    let fixture = Fixture::new("chunks");
    let path = fixture.glb();
    let mut scene = Scene::load(&path)?;
    let original = fs::read(&path)?;
    for trailer in [
        b"JSON".as_slice(),
        b"\0\0\0\0JSON",
        b"\0\0\0\0BIN\0",
        b"\x08\0\0\0EXT0",
    ] {
        let mut data = original.clone();
        data.extend_from_slice(trailer);
        let length = data.len() as u32;
        data[8..12].copy_from_slice(&length.to_le_bytes());
        fs::write(&path, data)?;
        assert!(scene.replace(&path).is_err());
        verify(&scene)?;
    }
    let mut bytes = original;
    let json_len = u32::from_le_bytes(bytes[12..16].try_into()?);
    bytes[12..16].copy_from_slice(&(json_len + 1).to_le_bytes());
    bytes.insert(20 + json_len as usize, b' ');
    let length = bytes.len() as u32;
    bytes[8..12].copy_from_slice(&length.to_le_bytes());
    fs::write(&path, bytes)?;
    assert!(scene.replace(&path).is_err());
    verify(&scene)
}

#[test]
fn malformed_imports_do_not_replace_the_current_scene() -> Result<()> {
    let fixture = Fixture::new("invalid");
    let mut scene = Scene::load(&fixture.glb())?;
    let original = fixture.external()?;
    for (pointer, value) in [
        ("/nodes/1/children", json!([1])),
        ("/nodes/1/children", json!([2, 2])),
        ("/nodes/2/scale", json!([1, 0, 1])),
        ("/nodes/0/mesh", json!(4294967296u64)),
        ("/meshes/0/primitives/0/attributes/POSITION", json!(99)),
        ("/meshes/0/primitives/0/material", json!(9)),
        ("/bufferViews/0/byteLength", json!(999999)),
        ("/images/0/uri", json!("missing.png")),
        ("/images/0/uri", json!("https://invalid.example/image.png")),
        ("/buffers/0/uri", json!("%2e%2e/mesh.bin")),
    ] {
        let mut doc = original.clone();
        *doc.pointer_mut(pointer).unwrap() = value;
        assert!(scene.replace(&fixture.write(&doc)?).is_err(), "{pointer}");
        verify(&scene)?;
    }
    let mut doc = original;
    doc["extensionsRequired"] = json!(["UNKNOWN_required"]);
    let path = fixture.write(&doc)?;
    let output = Command::new(env!("CARGO_BIN_EXE_peanut-assets"))
        .arg(path)
        .output()?;
    assert!(!output.status.success() && output.stdout.is_empty());
    assert!(String::from_utf8_lossy(&output.stderr).contains("UNKNOWN_required"));
    fs::write(fixture.glb(), b"glTF\x02\0\0\0\x04\0\0\0")?;
    assert!(scene.replace(&fixture.glb()).is_err());
    verify(&scene)
}
