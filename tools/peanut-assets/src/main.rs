use anyhow::{Context, Result, ensure};
use peanut_assets::{cache, dependencies::Dependencies, packet, scene::Scene};
use serde_json::json;
use std::fs::{self, File};
use std::io::{BufWriter, Read, Write};
use std::path::Path;

fn main() -> Result<()> {
    let mut args = std::env::args_os().skip(1);
    let usage = "usage: peanut-assets <scene.gltf|scene.glb>\n       peanut-assets compile INPUT OUTPUT.rayscene\n       peanut-assets compile-editor INPUT OUTPUT.rayscene [OUTPUT.deps [--cache-dir DIR]]\n       peanut-assets verify-deps INPUT MANIFEST";
    let file = args.next().context(usage)?;
    if file == "verify-deps" {
        let input = args.next().context(usage)?;
        let manifest = args.next().context(usage)?;
        ensure!(args.next().is_none(), usage);
        return verify_deps(Path::new(&input), Path::new(&manifest));
    }
    if file == "compile" || file == "compile-editor" {
        let input = args.next().context(usage)?;
        let output = args.next().context(usage)?;
        let editor = file == "compile-editor";
        let deps = if editor { args.next() } else { None };
        let cache_dir = match args.next() {
            Some(flag) => {
                ensure!(
                    flag == "--cache-dir"
                        && deps.as_deref().is_some_and(|path| path != "--cache-dir"),
                    usage
                );
                Some(args.next().context(usage)?)
            }
            None => None,
        };
        ensure!(
            deps.as_deref().is_none_or(|path| path != "--cache-dir"),
            usage
        );
        ensure!(args.next().is_none(), usage);
        return compile(
            Path::new(&input),
            Path::new(&output),
            editor,
            deps.as_deref().map(Path::new),
            cache_dir.as_deref().map(Path::new),
        );
    }
    ensure!(args.next().is_none(), usage);
    let path = Path::new(&file);
    let scene = Scene::load(path).with_context(|| format!("import {}", path.display()))?;
    inspect(&scene)
}

fn verify_deps(input: &Path, manifest: &Path) -> Result<()> {
    let (_, dependencies) = Scene::load_with_dependencies(input)
        .with_context(|| format!("import {}", input.display()))?;
    let mut expected = Vec::new();
    dependencies
        .write(&mut expected)
        .context("encode dependencies")?;

    // Use the stored manifest only as bytes. Read one extra byte to reject trailing data.
    let mut stored = Vec::new();
    File::open(manifest)
        .with_context(|| format!("open dependency manifest {}", manifest.display()))?
        .take(expected.len() as u64 + 1)
        .read_to_end(&mut stored)
        .with_context(|| format!("read dependency manifest {}", manifest.display()))?;
    ensure!(
        stored == expected,
        "dependency manifest {} does not match current import of {}",
        manifest.display(),
        input.display()
    );
    println!(
        "dependency manifest {} matches current import of {}",
        manifest.display(),
        input.display()
    );
    Ok(())
}

fn compile(
    input: &Path,
    output: &Path,
    editor: bool,
    deps: Option<&Path>,
    cache_dir: Option<&Path>,
) -> Result<()> {
    ensure!(
        output
            .extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("rayscene")),
        "output must have the .rayscene extension"
    );
    #[cfg(windows)]
    for output in std::iter::once(output).chain(deps) {
        ensure!(
            output.components().all(|part| match part {
                std::path::Component::Normal(name) => !name.as_encoded_bytes().contains(&b':'),
                _ => true,
            }),
            "output must not name a Windows alternate data stream"
        );
    }
    if let Some((dir, deps)) = cache_dir.zip(deps) {
        let (mut packet, dependencies) = cache::PreparedPacket::prepare(input, dir)
            .with_context(|| format!("import {}", input.display()))?;
        write_outputs(output, Some((deps, &dependencies)), |file| {
            packet.write_packet(file)
        })?;
        packet.publish();
        return Ok(());
    }
    let (scene, dependencies) = if deps.is_some() {
        Scene::load_with_dependencies(input).map(|(scene, deps)| (scene, Some(deps)))
    } else {
        Scene::load(input).map(|scene| (scene, None))
    }
    .with_context(|| format!("import {}", input.display()))?;

    write_outputs(output, deps.zip(dependencies.as_ref()), |file| {
        write_buffered(file, |writer| {
            if editor {
                packet::write_editor(&scene, writer)
            } else {
                packet::write(&scene, writer)
            }
        })
    })
}

fn write_outputs(
    output: &Path,
    manifest: Option<(&Path, &Dependencies)>,
    write_packet: impl FnOnce(File) -> Result<()>,
) -> Result<()> {
    write_new(output, |file| {
        write_packet(file)?;
        // A manifest failure also rolls back the packet created above.
        if let Some((path, dependencies)) = manifest {
            write_new(path, |file| {
                write_buffered(file, |writer| dependencies.write(writer))
            })?;
        }
        Ok(())
    })
}

fn write_buffered(
    file: File,
    write: impl FnOnce(&mut BufWriter<File>) -> Result<()>,
) -> Result<()> {
    let mut writer = BufWriter::new(file);
    write(&mut writer)?;
    Ok(writer.flush()?)
}

fn write_new(output: &Path, write: impl FnOnce(File) -> Result<()>) -> Result<()> {
    // Exclusive creation protects existing files, including aliases of the input.
    let file = File::create_new(output).with_context(|| format!("create {}", output.display()))?;
    if let Err(error) = write(file) {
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
