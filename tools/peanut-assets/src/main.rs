use anyhow::{Context, Result, ensure};
use peanut_assets::{packet, scene::Scene};
use serde_json::json;
use std::fs::{self, File};
use std::io::{BufWriter, Write};
use std::path::Path;

fn main() -> Result<()> {
    let mut args = std::env::args_os().skip(1);
    let usage = "usage: peanut-assets <scene.gltf|scene.glb>\n       peanut-assets compile INPUT OUTPUT.rayscene\n       peanut-assets compile-editor INPUT OUTPUT.rayscene";
    let file = args.next().context(usage)?;
    if file == "compile" || file == "compile-editor" {
        let input = args.next().context(usage)?;
        let output = args.next().context(usage)?;
        ensure!(args.next().is_none(), usage);
        return compile(
            Path::new(&input),
            Path::new(&output),
            file == "compile-editor",
        );
    }
    ensure!(args.next().is_none(), usage);
    let path = Path::new(&file);
    let scene = Scene::load(path).with_context(|| format!("import {}", path.display()))?;
    inspect(&scene)
}

fn compile(input: &Path, output: &Path, editor: bool) -> Result<()> {
    ensure!(
        output
            .extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("rayscene")),
        "output must have the .rayscene extension"
    );
    #[cfg(windows)]
    ensure!(
        output.components().all(|part| match part {
            std::path::Component::Normal(name) => !name.as_encoded_bytes().contains(&b':'),
            _ => true,
        }),
        "output must not name a Windows alternate data stream"
    );
    let scene = Scene::load(input).with_context(|| format!("import {}", input.display()))?;
    // Exclusive creation protects existing files, including aliases of the input.
    let file = File::create_new(output).with_context(|| format!("create {}", output.display()))?;
    let result: Result<()> = (|| {
        let mut writer = BufWriter::new(file);
        if editor {
            packet::write_editor(&scene, &mut writer)?;
        } else {
            packet::write(&scene, &mut writer)?;
        }
        writer.flush()?;
        Ok(())
    })();
    if let Err(error) = result {
        let error = match fs::remove_file(output) {
            Ok(()) => error,
            Err(cleanup) => error.context(format!("could not remove unfinished output: {cleanup}")),
        };
        return Err(error).with_context(|| format!("write {}", output.display()));
    }
    Ok(())
}

fn inspect(scene: &Scene) -> Result<()> {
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
