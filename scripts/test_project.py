"""Compare Studio's pre-save film with CLI EXRs after relocating a project."""

import argparse
import hashlib
import json
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image
from test_render import colors, command, fixture, preview, read_exr, rejection, success

ROOT = Path(__file__).resolve().parents[1]
STUDIO_HDR = ROOT / "examples/lighting/studio_small_09_1k.hdr"
STUDIO_SHA256 = "e7cfda5f4e98e623db12b8bfd0184e048488e4855d9c83e2751fb44a32e80c45"


def model(directory: Path) -> Path:
    source = fixture(directory)
    doc = json.loads(source.read_text(encoding="utf-8"))
    # The same UVs apply to both six-vertex quads. Keep the texture separate
    # to verify URI decoding, packing and change detection outside the glTF.
    uv = struct.pack("<12f", 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1)
    buffer = doc["buffers"][0]
    with (directory / buffer["uri"]).open("ab") as stream:
        stream.write(uv)
    doc["bufferViews"].append(
        {"buffer": 0, "byteOffset": buffer["byteLength"], "byteLength": len(uv)}
    )
    buffer["byteLength"] += len(uv)
    doc["accessors"].append(
        {
            "bufferView": len(doc["bufferViews"]) - 1,
            "componentType": 5126,
            "count": 6,
            "type": "VEC2",
        }
    )
    for primitive in doc["meshes"][0]["primitives"]:
        primitive["attributes"]["TEXCOORD_0"] = len(doc["accessors"]) - 1
    folder = directory / "color maps"
    folder.mkdir()
    Image.new("RGB", (2, 2), (80, 180, 250)).save(folder / "base coat.png")
    doc["images"] = [{"uri": "color%20maps/base%20coat.png"}]
    doc["textures"] = [{"source": 0}]
    doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
    # Reuse a one-slot instance ID for a different mesh after undo. The
    # emitter deliberately lives in the second slot, not in the shared first.
    doc["materials"][0].pop("emissiveFactor", None)
    doc["materials"][1]["emissiveFactor"] = [1, 0, 0]
    first = doc["meshes"][0]["primitives"][0]
    doc["meshes"].append({"primitives": [first]})
    doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
    doc["nodes"].append({"mesh": 1, "translation": [0, 0, -0.4]})
    # Moving this parent moves both the active camera and the mesh in the
    # source file; the project must keep their original world positions.
    scene = doc["scenes"][0]
    doc["nodes"].append({"children": scene["nodes"]})
    scene["nodes"] = [len(doc["nodes"]) - 1]
    source.write_text(json.dumps(doc), encoding="utf-8")
    return source


def verify_camera_table(
    cli: Path, project: Path, size: tuple[int, int], rgb: bytes
) -> None:
    # Exercise the real reader, with a valid checksum even for malformed records.
    body = project.read_bytes()[:-32]
    prefix, magic, table = body.rpartition(b"CAM1")
    (count,) = struct.unpack_from("<I", table)
    if not magic or count < 2 or len(table) != 4 + 20 * count:
        raise ValueError("expected a camera table with multiple entries")
    test = project.with_name("camera-table.peanut")
    output = test.with_suffix(".exr")
    args = (cli, "render", test, "--output", output)

    def write(data: bytes) -> None:
        test.write_bytes(data + hashlib.sha256(data).digest())

    for records, diagnostic in (
        (bytes(4), "empty project camera table"),
        (table[:-1], "invalid project count"),
        (table[:4] + bytes(8) + table[12:], "camera ID"),
        (table[:24] + table[4:12] + table[32:], "duplicate project camera ID"),
        (table[:-20] + b"\xff" * 8 + table[-12:], "incompatible project camera ID"),
        (table[:-4] + struct.pack("<f", float("inf")), "non-finite project"),
        (table + b"\0", "unexpected data"),
    ):
        write(prefix + magic + records)
        rejection(command(*args), diagnostic)
        if output.exists():
            raise ValueError("malformed camera data produced an image")

    # BOX2 without CAM1 used the exact source's camera translations.
    write(prefix)
    success(command(*args))
    if colors(read_exr(output, size, aovs=False)).tobytes() != rgb:
        raise ValueError("legacy BOX2 lost its imported camera")


def check_aovs(scene: Path, planes: dict[str, np.ndarray]) -> None:
    # Native FilmAov order, independent of the alphabetically sorted EXR planes.
    channels = (
        *(f"albedo.{c}" for c in "RGB"),
        *(f"normal.{c}" for c in "XYZ"),
        *(f"direct.{c}" for c in "RGB"),
        *(f"indirect.{c}" for c in "RGB"),
        *(f"emission.{c}" for c in "RGB"),
        "Z",
        "material.ID",
        "object.low",
        "object.high",
    )
    if set(channels) != planes.keys() - {"R", "G", "B"}:
        raise ValueError("Studio AOV layout does not cover every EXR channel")
    # Compare words as bytes, without converting float or unsigned ID values.
    raw = scene.with_suffix(".aov").read_bytes()
    words = np.frombuffer(raw, dtype=np.uint32).reshape(-1, len(channels))
    for index, name in enumerate(channels):
        if words[:, index].tobytes() != planes[name].tobytes():
            raise ValueError(f"{scene.name}: CLI {name} differs from Studio")


def verify(editor: Path, cli: Path, root: Path) -> None:
    source = root / "模型"
    source.mkdir()
    sky = STUDIO_HDR.read_bytes()
    digest = hashlib.sha256(sky).hexdigest()
    if digest != STUDIO_SHA256:
        raise ValueError(
            f"{STUDIO_HDR}: expected SHA-256 {STUDIO_SHA256}, got {digest}"
        )
    hdr = source / "棚拍.hdr"
    hdr.write_bytes(sky)
    home = root / "工作 室"
    home.mkdir()
    original = model(source)
    # Only the authoring origin changes. Saved absolute transforms and the
    # automatic camera must stay in the same coordinate system after relinking.
    changed = json.loads(original.read_text(encoding="utf-8"))
    changed["nodes"][0]["translation"] = [100, 0, 0]
    shifted = source / "新原点.gltf"
    shifted.write_text(json.dumps(changed), encoding="utf-8")
    changed = json.loads(original.read_text(encoding="utf-8"))
    changed["nodes"][-1]["translation"] = [100, 0, 0]
    shared = source / "整体平移.gltf"
    shared.write_text(json.dumps(changed), encoding="utf-8")
    success(command(editor, "--project", original, hdr, home, shifted, shared))
    source.rename(root / "offline")
    moved = home.rename(root / "移动 工程")
    size = (160, 120)
    references = []
    projects = (
        "orbit",
        "camera",
        "pinned",
        "translated",
        "parent",
        "shared",
        "reverse",
    )
    for name in projects:
        scene = moved / f"{name}.peanut"
        output = moved / f"线性 {name}.exr"
        png = output.with_suffix(".png")
        args = (cli, "render", scene, "--output", output, "--preview", png, "--aovs")
        success(command(*args))
        planes = read_exr(output, size, aovs=True)
        linear = colors(planes)
        expected = scene.with_suffix(".rgb").read_bytes()
        if linear.tobytes() != expected:
            raise ValueError(f"{name}: CLI film differs from the Studio input to save")
        check_aovs(scene, planes)
        references.append(expected)
        preview(png, linear, 1.5)
        rejection(command(*args), "already exists")
    if references[0] == references[1]:
        raise ValueError("imported camera produced the same image as the orbit view")

    # Overriding the imported camera and preview exposure must not alter
    # the stored project, and EV must not leak into the linear output.
    project = moved / "camera.peanut"
    verify_camera_table(cli, project, size, references[1])
    before = project.read_bytes()
    output = moved / "override.exr"
    png = output.with_suffix(".png")
    render = (cli, "render", project, "--output")
    success(
        command(*render, output, "--camera", "0", "--preview", png, "--exposure", "-1")
    )
    linear = colors(read_exr(output, size, aovs=False))
    if linear.tobytes() != references[0] or before != project.read_bytes():
        raise ValueError(
            "camera or exposure override changed the project or linear film"
        )
    preview(png, linear, -1)

    rejected = moved / "rejected.exr"
    rejection(command(*render, rejected, "--environment", hdr), "already defines")
    textures = list(moved.rglob("base coat.png"))
    if not textures:
        raise ValueError("missing external texture")
    for texture in textures:
        Image.new("RGB", (2, 2), (255, 0, 0)).save(texture)
    rejection(command(*render, rejected), "content changed")
    for texture in textures:
        texture.rename(texture.with_suffix(".missing"))
    rejection(command(*render, rejected), "Cannot load project asset")
    if rejected.exists() or before != project.read_bytes():
        raise ValueError("rejected input created output or modified the project")
    print(
        f"Project: {len(projects)} exact films including shared and reordered materials; "
        "all 19 AOV channels, PNG, relocation and dependency checks passed"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor_check", type=Path)
    parser.add_argument("peanut", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.editor_check.resolve(), args.peanut.resolve(), Path(tmp))
