"""Check GPU material sampling, visibility, and diagnostic images."""

import argparse
import base64
import io
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path
from typing import Any

from PIL import Image
from test_diagnostics import pixel
from test_scene_packet import compile_packet, make_fixture

Ray = tuple[float, float, float, float, float, float]
Hit = dict[str, Any]

PIXELS = (
    (160, 144, 200, 0),
    (224, 112, 240, 255),
    (128, 192, 232, 0),
    (192, 160, 208, 255),
)


def sample(exe: Path, packet: Path, *rays: Ray) -> subprocess.CompletedProcess[str]:
    data = [str(len(rays)), *(" ".join(map(str, ray)) for ray in rays)]
    return subprocess.run(
        [exe, "sample", packet],
        input="\n".join(data) + "\n",
        text=True,
        capture_output=True,
        check=False,
        timeout=60,
    )


def hits(exe: Path, packet: Path, *rays: Ray) -> list[Hit]:
    result = sample(exe, packet, *rays)
    if result.returncode:
        raise ValueError(f"sample {packet.name}: {result.stderr}")
    rows = [json.loads(row) for row in result.stdout.splitlines()]
    if len(rows) != len(rays):
        raise ValueError(f"{packet.name}: expected {len(rays)} rows, got {rows}")
    return rows


def expect(hit: Hit, /, **values: Any) -> None:
    for key, want in values.items():
        got = hit[key]
        if isinstance(want, list):
            matches = (
                isinstance(got, list)
                and len(got) == len(want)
                and all(
                    math.isclose(a, b, rel_tol=0, abs_tol=2e-5)
                    for a, b in zip(got, want)
                )
            )
        elif isinstance(want, float):
            matches = math.isclose(got, want, rel_tol=0, abs_tol=2e-5)
        else:
            matches = got == want
        if not matches:
            raise ValueError(f"{key}: got {got}, expected {want} in {hit}")


def unit(x: float, y: float, z: float) -> list[float]:
    length = math.hypot(x, y, z)
    return [x / length, y / length, z / length]


def srgb(byte: int) -> float:
    value = byte / 255
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def verify_images(exe: Path, packet: Path, output: Path) -> None:
    result = subprocess.run(
        [exe, "materials", packet, output, "132", "110"],
        capture_output=True,
        text=True,
        check=False,
        timeout=90,
    )
    if result.returncode:
        raise ValueError(f"materials {packet.name}: {result.stderr}")
    channels = {
        "geometric",
        "normal",
        "uv",
        "depth",
        "material",
        "instance",
        "albedo",
        "barycentric",
        "orm",
        "emissive",
        "alpha",
    }
    names = {path.name for path in output.iterdir()}
    if names != {f"{channel}.png" for channel in channels}:
        raise ValueError(f"unexpected material diagnostic files: {sorted(names)}")
    for channel in sorted(channels):
        pixel(output, channel, (0, 0), (0, 0, 0))

    # Same auto framing as test_diagnostics.py: top-right texel of the
    # unmirrored textured triangle. Albedo/emissive are encoded for display.
    point = (38, 100)
    pixel(output, "albedo", point, (255, 0, 0))
    pixel(
        output,
        "normal",
        point,
        tuple(round((n * 0.5 + 0.5) * 255) for n in unit(153, 1, 205)),
    )
    pixel(output, "orm", point, (255, 255, 0))
    pixel(output, "alpha", point, (255, 255, 255))
    pixel(output, "emissive", point, (0, 0, 0))


def verify_instance_materials(compiler: Path, exe: Path, directory: Path) -> None:
    packet = make_fixture(compiler, directory)
    front: Ray = (0.625, 0.125, 2, 0, 0, -1)
    # The mirrored instance reflects X and scales X/Y; both rays hit the same UV.
    mirror: Ray = (3.75, 2.375, 2, 0, 0, -1)
    back: Ray = (3.75, 2.375, -3, 0, 0, 1)
    original, mirrored, rejected = hits(exe, packet, front, mirror, back)
    # This UV is within the top-right texel but not at its center.
    expect(
        original,
        hit=True,
        objectId=1,
        material=0,
        baseColor=[1, 0, 0],
        normal=unit(153, 1, 205),
    )
    expect(
        mirrored,
        hit=True,
        objectId=3,
        material=0,
        baseColor=[1, 0, 0],
        normal=unit(-153, 1, 205),
    )
    expect(rejected, hit=False)

    # Same v1 scene packet object record as test_scene_trace.py; override slot 0 only
    # on the identity instance, replacing the textured material with Solid.
    data = bytearray(packet.read_bytes())
    struct.pack_into("<I", data, 448, 1)
    data[452:452] = struct.pack("<II", 0, 1)
    edited = directory / "override.rayscene"
    edited.write_bytes(data)
    solid, unaffected = hits(exe, edited, front, mirror)
    expect(solid, material=1, baseColor=[0.25, 0.5, 0.75], normal=[0, 0, 1])
    expect(unaffected, material=0, baseColor=[1, 0, 0])
    verify_images(exe, packet, directory / "material_images")


def data_uri(mime: str, raw: bytes) -> str:
    return f"data:{mime};base64,{base64.b64encode(raw).decode('ascii')}"


def layered_scene(*, flat: bool = False) -> dict[str, Any]:
    # CCW triangles: MASK at z=0, default material behind at z=-1,
    # and a separate double-sided OPAQUE triangle at x=3.
    raw = bytearray()
    views = []
    accessors = []

    def attribute(values: tuple[float, ...], kind: str, **bounds: Any) -> int:
        data = struct.pack(f"<{len(values)}f", *values)
        views.append({"buffer": 0, "byteOffset": len(raw), "byteLength": len(data)})
        raw.extend(data)
        accessors.append(
            dict(
                bufferView=len(views) - 1,
                componentType=5126,
                count=3,
                type=kind,
                **bounds,
            )
        )
        return len(accessors) - 1

    def position(x: int, z: int) -> int:
        return attribute(
            (x, 0, z, x + 2, 0, z, x, 2, z),
            "VEC3",
            min=[x, 0, z],
            max=[x + 2, 2, z],
        )

    normal = attribute((0, 0, 1) * 3, "VEC3")
    uv = attribute((0, 0, 2, 0, 0, 2), "VEC2")
    # Both variants must derive the tangent from UVs. Without NORMAL, glTF
    # requires a flat face normal and the supplied +Y tangent must be ignored.
    frame = (
        {"TANGENT": attribute((0, 1, 0, 1) * 3, "VEC4")} if flat else {"NORMAL": normal}
    )
    png = io.BytesIO()
    pixels = bytes(channel for pixel in PIXELS for channel in pixel)
    Image.frombytes("RGBA", (2, 2), pixels).save(png, format="PNG")
    primitives = [
        # UV increases along +X/+Y, so the generated basis is known.
        {
            "attributes": {
                "POSITION": position(0, 0),
                **frame,
                "TEXCOORD_0": uv,
            },
            "material": 0,
        },
        {"attributes": {"POSITION": position(0, -1)}},
        {"attributes": {"POSITION": position(3, 0), "NORMAL": normal}, "material": 1},
    ]
    return {
        "asset": {"version": "2.0"},
        "buffers": [
            {
                "byteLength": len(raw),
                "uri": data_uri("application/octet-stream", bytes(raw)),
            }
        ],
        "bufferViews": views,
        "accessors": accessors,
        "images": [{"uri": data_uri("image/png", png.getvalue())}],
        # Even with a nearest min filter, use mag at LOD 0. The other binding
        # omits its sampler, exercising the bilinear default.
        "samplers": [{"magFilter": 9729, "minFilter": 9728}],
        "textures": [{"source": 0}, {"source": 0, "sampler": 0}],
        "materials": [
            {
                "alphaMode": "MASK",
                "alphaCutoff": 0.25,
                "pbrMetallicRoughness": {
                    "baseColorFactor": [0.5, 0.75, 1, 0.5],
                    "baseColorTexture": {"index": 0},
                    "metallicFactor": 0.6,
                    "roughnessFactor": 0.8,
                    "metallicRoughnessTexture": {"index": 1},
                },
                "emissiveFactor": [0.75, 0.5, 0.25],
                "emissiveTexture": {"index": 1},
                "normalTexture": {"index": 1, "scale": 0.5},
                "occlusionTexture": {"index": 1, "strength": 0.5},
            },
            {
                "doubleSided": True,
                "pbrMetallicRoughness": {"baseColorFactor": [0.25, 0.5, 0.75, 0.2]},
            },
        ],
        "meshes": [{"primitives": primitives}],
        "nodes": [{"mesh": 0}],
        "scenes": [{"nodes": [0]}],
        "scene": 0,
    }


def verify_layered(compiler: Path, exe: Path, directory: Path) -> None:
    source = directory / "layered.gltf"
    packet = directory / "layered.rayscene"
    doc = layered_scene()
    source.write_text(json.dumps(doc), encoding="utf-8")
    compile_packet(compiler, source, packet)
    center: Ray = (0.5, 0.5, 2, 0, 0, -1)
    behind, equal, above, culled, front, back = hits(
        exe,
        packet,
        (0.25, 0.5, 2, 0, 0, -1),
        center,
        (0.75, 0.5, 2, 0, 0, -1),
        (0.75, 0.5, -2, 0, 0, 1),
        (3.5, 0.5, 2, 0, 0, -1),
        (3.5, 0.5, -2, 0, 0, 1),
    )
    expect(behind, hit=True, slot=1, material=None, t=3.0)
    expect(above, hit=True, slot=0, material=0, alpha=0.5, t=2.0)
    expect(culled, hit=False)
    expect(front, hit=True, material=1, alpha=1.0, normal=[0, 0, 1])
    expect(back, hit=True, material=1, alpha=1.0, normal=[0, 0, -1])

    # At UV=(.5,.5) all four texels have equal weights. Decode sRGB before
    # mixing; data channels instead interpolate the stored linear values.
    color = [sum(srgb(pixel[i]) for pixel in PIXELS) / 4 for i in range(3)]
    r, g, b = [sum(pixel[i] for pixel in PIXELS) / (4 * 255) for i in range(3)]
    expect(
        equal,
        hit=True,
        slot=0,
        material=0,
        uv=[0.5, 0.5],
        t=2.0,
        alpha=0.25,
        baseColor=[0.5 * color[0], 0.75 * color[1], color[2]],
        emissive=[0.75 * color[0], 0.5 * color[1], 0.25 * color[2]],
        metallic=0.6 * b,
        roughness=0.8 * g,
        occlusion=0.5 + 0.5 * r,
        normal=unit(0.5 * (2 * r - 1), 0.5 * (2 * g - 1), 2 * b - 1),
    )

    source = directory / "flat.gltf"
    packet = directory / "flat.rayscene"
    source.write_text(json.dumps(layered_scene(flat=True)), encoding="utf-8")
    compile_packet(compiler, source, packet)
    (flat_hit,) = hits(exe, packet, center)
    expect(flat_hit, hit=True, material=0, normal=equal["normal"])

    doc["materials"][0]["alphaMode"] = "BLEND"
    source = directory / "blend.gltf"
    packet = directory / "blend.rayscene"
    source.write_text(json.dumps(doc), encoding="utf-8")
    compile_packet(compiler, source, packet)
    result = sample(exe, packet, center)
    if result.returncode == 0 or "BLEND" not in result.stderr:
        raise ValueError(f"expected sample to reject BLEND: {result}")


def verify_wrap(compiler: Path, exe: Path, directory: Path) -> None:
    doc = layered_scene()
    # One image, three bindings; nearest makes the selected texel unambiguous.
    doc["samplers"] = [
        {"magFilter": 9728, "wrapS": mode} for mode in (10497, 33648, 33071)
    ]
    doc["textures"] = [{"source": 0, "sampler": i} for i in range(3)]
    material = doc["materials"][0]
    material["alphaMode"] = "OPAQUE"
    material["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"] = 2
    source = directory / "wrap.gltf"
    packet = directory / "wrap.rayscene"
    source.write_text(json.dumps(doc), encoding="utf-8")
    compile_packet(compiler, source, packet)

    rays: tuple[Ray, ...] = (
        (1.25, 0.25, 2, 0, 0, -1),
        (1.75, 0.125, 2, 0, 0, -1),
    )
    left, right = PIXELS[:2]
    # REPEAT selects left then right, MIRRORED_REPEAT the reverse,
    # and CLAMP_TO_EDGE always samples the right column.
    for i, hit in enumerate(hits(exe, packet, *rays)):
        repeat = left if i == 0 else right
        mirror = right if i == 0 else left
        expect(
            hit,
            hit=True,
            material=0,
            uv=list(rays[i][:2]),
            baseColor=[0.5 * srgb(repeat[0]), 0.75 * srgb(repeat[1]), srgb(repeat[2])],
            emissive=[
                0.75 * srgb(mirror[0]),
                0.5 * srgb(mirror[1]),
                0.25 * srgb(mirror[2]),
            ],
            roughness=0.8 * right[1] / 255,
            metallic=0.6 * right[2] / 255,
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        verify_instance_materials(
            args.compiler.resolve(), args.exe.resolve(), directory
        )
        verify_layered(args.compiler.resolve(), args.exe.resolve(), directory)
        verify_wrap(args.compiler.resolve(), args.exe.resolve(), directory)
    print("RTX materials: sampling, visibility, overrides, wrap modes and PNGs passed")
