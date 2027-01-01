"""Black-box checks for scene presets, asset compilation, and optional RTX sampling."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path
from typing import Any

Gltf = dict[str, Any]


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def run(
    *args: Path | str, cwd: Path, stdin: str | None = None, reject: bool = False
) -> str:
    result = subprocess.run(
        args,
        cwd=cwd,
        input=stdin,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
        check=False,
    )
    expected = "failure" if reject else "success"
    require(
        (result.returncode != 0) == reject,
        f"Expected {expected} from {args}, got exit {result.returncode}\n"
        f"{result.stdout}{result.stderr}",
    )
    return result.stdout


def generate(generator: Path, path: Path, preset: str, *args: str) -> bytes:
    path.parent.mkdir()
    run(generator, preset, path, *args, cwd=path.parent)
    require(
        set(path.parent.iterdir()) == {path}, f"{preset}: expected a single GLB file"
    )
    return path.read_bytes()


def gltf_json(data: bytes) -> Gltf:
    require(len(data) >= 20, "Truncated GLB header")
    magic, version, size, json_size, tag = struct.unpack_from("<4sIII4s", data)
    require((magic, version, size) == (b"glTF", 2, len(data)), "Invalid GLB header")
    end = 20 + json_size
    require(tag == b"JSON" and end <= size, "Invalid GLB JSON chunk")
    doc = json.loads(data[20:end])
    for resource in doc["buffers"] + doc.get("images", []):
        require(
            resource.get("uri", "data:").startswith("data:"),
            "GLB references an external resource",
        )
    return doc


def mesh_nodes(doc: Gltf) -> list[Gltf]:
    scene = doc["scenes"][doc.get("scene", 0)]
    return [doc["nodes"][i] for i in scene["nodes"] if "mesh" in doc["nodes"][i]]


def translation(node: Gltf) -> tuple[float, ...]:
    return tuple(node.get("translation", (0, 0, 0)))


def grid_positions(side: int) -> list[tuple[float, float, float]]:
    half = (side - 1) / 2
    return [(x - half, y - half, 0) for y in range(side) for x in range(side)]


def primitive(doc: Gltf, node: Gltf) -> Gltf:
    (item,) = doc["meshes"][node["mesh"]]["primitives"]
    return item


def position_bounds(doc: Gltf, item: Gltf) -> tuple[list[float], list[float]]:
    accessor = doc["accessors"][item["attributes"]["POSITION"]]
    return accessor["min"], accessor["max"]


def close(actual: float, expected: float) -> bool:
    return math.isclose(actual, expected, rel_tol=0, abs_tol=2e-5)


def check_material_grid(doc: Gltf) -> None:
    nodes = mesh_nodes(doc)
    require(
        [translation(node) for node in nodes] == grid_positions(5),
        "material-grid: expected a centered 5×5 XY grid in lower-left row order",
    )
    for i, node in enumerate(nodes):
        item = primitive(doc, node)
        lo, hi = position_bounds(doc, item)
        scale = node.get("scale", [1, 1, 1])
        require(
            all(
                close(a * s, -0.4) and close(b * s, 0.4)
                for a, b, s in zip(lo, hi, scale)
            ),
            f"material-grid: sphere {i} must have radius 0.4",
        )
        pbr = doc["materials"][item["material"]]["pbrMetallicRoughness"]
        require(
            close(pbr.get("metallicFactor", 1), (i % 5) / 4)
            and close(pbr.get("roughnessFactor", 1), (i // 5) / 4),
            f"material-grid: sphere {i} has incorrect PBR factors {pbr}",
        )


def check_sphere_grid(doc: Gltf, side: int) -> None:
    nodes = mesh_nodes(doc)
    require(
        [translation(node) for node in nodes] == grid_positions(side),
        f"sphere-grid {side}: incorrect grid layout",
    )
    require(
        len(doc["meshes"]) == 1 and {node["mesh"] for node in nodes} == {0},
        f"sphere-grid {side}: spheres must share one mesh",
    )
    require(
        len(doc["materials"]) == 1 and primitive(doc, nodes[0])["material"] == 0,
        f"sphere-grid {side}: spheres must share one material",
    )


def check_light_grid(doc: Gltf, side: int) -> None:
    label = f"light-grid {side}"
    nodes = mesh_nodes(doc)
    require(
        [translation(node) for node in nodes]
        == [(0, 0, 0), *((x, y, 1.5) for x, y, _ in grid_positions(side))],
        f"{label}: expected a receiver followed by row-major emitters",
    )
    receiver, *lights = nodes
    require(
        len(doc["meshes"]) == 2
        and receiver["mesh"] == 1
        and {node["mesh"] for node in lights} == {0},
        f"{label}: expected receiver mesh 1 and shared emitter mesh 0",
    )
    require(
        receiver.get("rotation", [0, 0, 0, 1]) == [0, 0, 0, 1]
        and receiver.get("scale") == [side] * 3,
        f"{label}: incorrect receiver orientation or size",
    )
    require(
        all(
            node.get("rotation") in ([0, 1, 0, 0], [0, -1, 0, 0])
            and node.get("scale") == [0.25] * 3
            for node in lights
        ),
        f"{label}: incorrect emitter orientation or size",
    )
    a, b = primitive(doc, receiver), primitive(doc, lights[0])
    require(
        a["attributes"] == b["attributes"]
        and a["indices"] == b["indices"]
        and position_bounds(doc, a) == ([-0.5, -0.5, 0], [0.5, 0.5, 0]),
        f"{label}: expected shared unit XY panel geometry",
    )
    require(
        len(doc["materials"]) == 2 and (a["material"], b["material"]) == (1, 0),
        f"{label}: expected receiver material 1 and emitter material 0",
    )
    for index, color, roughness, emission in (
        (0, [0, 0, 0, 1], 1, [1, 0.85, 0.65]),
        (1, [0.75, 0.75, 0.75, 1], 0.8, [0, 0, 0]),
    ):
        material = doc["materials"][index]
        pbr = material["pbrMetallicRoughness"]
        require(
            pbr["baseColorFactor"] == color
            and pbr["metallicFactor"] == 0
            and pbr["roughnessFactor"] == roughness
            and material["emissiveFactor"] == emission,
            f"{label}: incorrect color, PBR, or emission for material {index}",
        )


def check_instancing(doc: Gltf) -> None:
    nodes = sorted(mesh_nodes(doc), key=translation)
    require(
        [translation(node) for node in nodes] == [(-1, 0, 0), (0, 0, 0), (1, 0, 0)],
        "instancing: expected three spheres at x=-1, 0, 1",
    )
    first, second, third = nodes
    require(
        first["mesh"] == second["mesh"] != third["mesh"],
        "instancing: only the first two spheres should share a mesh",
    )
    a, b = primitive(doc, first), primitive(doc, third)
    require(
        a["material"] != b["material"]
        and doc["materials"][a["material"]]["pbrMetallicRoughness"]
        != doc["materials"][b["material"]]["pbrMetallicRoughness"],
        "instancing: the third sphere must have different material values",
    )
    require(
        a["attributes"] == b["attributes"] and a["indices"] == b["indices"],
        "instancing: both meshes must reuse vertex and index accessors",
    )


def check_area_light(doc: Gltf) -> None:
    receiver = emitter = False
    for node in mesh_nodes(doc):
        for item in doc["meshes"][node["mesh"]]["primitives"]:
            lo, hi = position_bounds(doc, item)
            if sum(b > a for a, b in zip(lo, hi)) != 2:
                continue
            material = doc["materials"][item["material"]]
            if any(value > 0 for value in material.get("emissiveFactor", [])):
                emitter = True
            else:
                pbr = material.get("pbrMetallicRoughness", {})
                color = pbr.get("baseColorFactor", [1, 1, 1, 1])
                receiver |= pbr.get("metallicFactor", 1) < 1 and max(color[:3]) > 0
    require(receiver and emitter, "area-light: missing diffuse or emissive panel")


def compile_assets(assets: Path, source: Path, data: bytes) -> Path:
    folder = source.parent
    render, editor, deps = (
        folder / "render.rayscene",
        folder / "editor.rayscene",
        folder / "editor.deps",
    )
    run(assets, "compile", source, render, cwd=folder)
    run(assets, "compile-editor", source, editor, deps, cwd=folder)
    for packet, version in ((render, 1), (editor, 2)):
        with packet.open("rb") as stream:
            header = stream.read(12)
        require(
            header == struct.pack("<8sI", b"RAYSCENE", version),
            f"{source.stem}: invalid {packet.name} header",
        )
    expected = struct.pack("<8sII", b"PNDEPS01", 1, 0) + hashlib.sha256(data).digest()
    require(deps.read_bytes() == expected, f"{source.stem}: unexpected dependencies")
    return render


def sample_material_grid(peanut: Path, packet: Path) -> None:
    # Avoid the poles and symmetric triangle edges.
    rays = [f"{x + 0.05} {y + 0.06} 2 0 0 -1" for x, y, _ in grid_positions(5)]
    request = "\n".join([str(len(rays)), *rays, ""])
    output = run(peanut, "sample", packet, cwd=packet.parent, stdin=request)
    rows = [json.loads(line) for line in output.splitlines()]
    require(len(rows) == len(rays), "sample: expected one result per ray")
    for i, row in enumerate(rows):
        require(
            row["hit"] is True and 1.6 <= row["t"] <= 1.7,
            f"sample: ray {i} missed the front of its sphere: {row}",
        )
        require(
            close(row["metallic"], (i % 5) / 4)
            and close(row["roughness"], (i // 5) / 4),
            f"sample: ray {i} returned incorrect PBR values: {row}",
        )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generator", type=Path)
    parser.add_argument("assets", type=Path)
    parser.add_argument("peanut", nargs="?", type=Path)
    args = parser.parse_args()
    generator = args.generator.resolve(strict=True)
    assets = args.assets.resolve(strict=True)
    peanut = args.peanut.resolve(strict=True) if args.peanut else None

    with tempfile.TemporaryDirectory(prefix="peanut-scene-dsl-") as temp:
        root = Path(temp)
        for preset, validate in (
            ("material-grid", check_material_grid),
            ("sphere-grid", lambda doc: check_sphere_grid(doc, 10)),
            ("light-grid", lambda doc: check_light_grid(doc, 10)),
            ("instancing", check_instancing),
            ("area-light", check_area_light),
        ):
            source = root / preset / f"{preset}.glb"
            data = generate(generator, source, preset)
            validate(gltf_json(data))
            repeat = root / f"{preset}-repeat" / "repeat.glb"
            require(
                generate(generator, repeat, preset) == data,
                f"{preset}: generation was not deterministic",
            )
            packet = compile_assets(assets, source, data)
            if peanut is not None and preset == "material-grid":
                sample_material_grid(peanut, packet)

        existing = root / "material-grid" / "material-grid.glb"
        original = existing.read_bytes()
        for preset in ("instancing", "light-grid"):
            run(generator, preset, existing, cwd=root, reject=True)
            require(
                existing.read_bytes() == original,
                f"{preset}: existing GLB was modified",
            )

        invalid = root / "invalid.glb"
        run(generator, "unknown-preset", invalid, cwd=root, reject=True)
        require(not invalid.exists(), "unknown-preset: left an invalid output")
        for preset, validate_grid in (
            ("sphere-grid", check_sphere_grid),
            ("light-grid", check_light_grid),
        ):
            for side in (1, 128):
                path = root / f"{preset}-{side}" / "grid.glb"
                data = generate(generator, path, preset, str(side))
                validate_grid(gltf_json(data), side)
            for extra in (
                ("0",),
                ("129",),
                ("3x",),
                ("-1",),
                ("+3",),
                (" 3",),
                ("18446744073709551617",),
                ("3", "extra"),
            ):
                run(generator, preset, invalid, *extra, cwd=root, reject=True)
                require(
                    not invalid.exists(), f"{preset} {extra}: left an invalid output"
                )

    print(
        "Scene DSL integration passed" + (" (including RTX sample)" if peanut else "")
    )


if __name__ == "__main__":
    main()
