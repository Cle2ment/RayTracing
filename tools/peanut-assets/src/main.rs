use anyhow::{Context, Result, ensure};
use peanut_assets::scene::Scene;
use serde_json::json;
use std::path::Path;

fn main() -> Result<()> {
    let mut args = std::env::args_os().skip(1);
    let usage = "usage: peanut-assets <scene.gltf|scene.glb>";
    let file = args.next().context(usage)?;
    ensure!(args.next().is_none(), usage);
    let path = Path::new(&file);
    let scene = Scene::load(path).with_context(|| format!("import {}", path.display()))?;
    let asset = scene.asset();
    let meshes: Vec<_> = asset
        .meshes
        .iter()
        .map(|mesh| {
            let slots: Vec<_> = mesh.primitives.iter().map(|p| p.material).collect();
            json!({
                "vertices": mesh.positions.len(), "triangles": mesh.triangles.len(),
                "min": mesh.min, "max": mesh.max, "materialSlots": slots,
            })
        })
        .collect();
    let instances: Vec<_> = scene
        .snapshot()
        .instances
        .iter()
        .map(|instance| {
            let node = &scene.document().nodes()[&instance.object];
            let m = instance.world;
            json!({
                "id": instance.object, "name": node.name, "parent": node.parent,
                "mesh": instance.mesh, "mirrored": instance.mirrored,
                "objectToWorld": [m.row(0).to_array(), m.row(1).to_array(), m.row(2).to_array()],
            })
        })
        .collect();
    let report = json!({
        "meshes": meshes, "instances": instances, "nodes": scene.document().nodes().len(),
        "materials": asset.materials.materials.len(), "images": asset.materials.images.len(),
        "warnings": asset.warnings,
    });
    println!("{}", serde_json::to_string_pretty(&report)?);
    Ok(())
}
