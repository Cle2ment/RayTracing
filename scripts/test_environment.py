"""Check the RTX Lambert environment integrator against analytic radiance."""

from __future__ import annotations

import argparse
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path

from PIL import Image
from test_scene_packet import compile_packet, make_fixture

RGB = tuple[float, float, float]
BLACK = (0.0, 0.0, 0.0)
BASE = (0.5, 0.75, 1.0)
METALLIC = 0.25
EMISSIVE = (0.125, 0.0625, 0.25)
HDR_HEADER = b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n"
SOLID_TRIANGLE_PIXEL = (4, 6)


def run(
    exe: Path,
    packet: Path,
    hdr: Path,
    output: Path,
    width: int,
    height: int,
    spp: int,
    seed: int,
    camera: int | None = None,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [
            exe,
            "environment",
            packet,
            hdr,
            output,
            str(width),
            str(height),
            str(spp),
            str(seed),
            *([] if camera is None else [str(camera)]),
        ],
        capture_output=True,
        text=True,
        timeout=90,
        check=False,
    )


def preview_byte(radiance: float) -> int:
    x = radiance / (1 + radiance)
    encoded = 12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055
    return round(255 * encoded)


def render(
    exe: Path,
    packet: Path,
    hdr: Path,
    output: Path,
    width: int,
    height: int,
    spp: int,
    seed: int,
    camera: int | None = None,
) -> list[list[RGB]]:
    result = run(exe, packet, hdr, output, width, height, spp, seed, camera)
    if result.returncode or "[cleanup]" in result.stderr:
        raise ValueError(f"environment {output.name}: {result}")
    if {p.name for p in output.iterdir()} != {"linear.pfm", "preview.png"}:
        raise ValueError(f"{output.name}: expected linear.pfm and preview.png")
    pfm = (output / "linear.pfm").read_bytes()
    header = f"PF\n{width} {height}\n-1.0\n".encode("ascii")
    if not pfm.startswith(header) or len(pfm) != len(header) + width * height * 12:
        raise ValueError(f"{output.name}: invalid little-endian RGB PFM")
    pixels = list(struct.iter_unpack("<3f", pfm[len(header) :]))
    rows = [pixels[i * width : (i + 1) * width] for i in reversed(range(height))]
    with Image.open(output / "preview.png") as image:
        if image.size != (width, height) or image.mode != "RGB":
            raise ValueError(f"{output.name}: invalid preview size/mode")
        for y, row in enumerate(rows):
            for x, rgb in enumerate(row):
                if not all(math.isfinite(c) and c >= 0 for c in rgb):
                    raise ValueError(
                        f"{output.name}: invalid radiance at {(x, y)}: {rgb}"
                    )
                got = image.getpixel((x, y))
                expected = tuple(preview_byte(c) for c in rgb)
                if not isinstance(got, tuple) or any(
                    abs(a - b) > 1 for a, b in zip(got, expected)
                ):
                    raise ValueError(
                        f"{output.name}: preview at {(x, y)}: {got} != {expected}"
                    )
    return rows


def expect_rgb(
    label: str, got: tuple[float, ...], expected: tuple[float, ...], tolerance: float
) -> None:
    if (
        len(got) != 3
        or len(expected) != 3
        or any(abs(a - b) > tolerance for a, b in zip(got, expected))
    ):
        raise ValueError(f"{label}: {got} != {expected} (±{tolerance})")


def plane(compiler: Path, directory: Path, *, blocked: bool = False) -> Path:
    # For the solid MASK, put the camera under the cover so only shadow rays
    # see it. The transparent variant starts above the cover.
    # Translate the pair far from zero, leaving a four-ULP gap. A bias
    # proportional to absolute world position would jump past the blocker.
    offset = 1024 if blocked else 0
    cover_z, camera_z = (2**-11, 2**-12) if blocked else (1.0, 3.0)
    levels = (0.0, cover_z)
    stem = "blocked" if blocked else "plane"
    raw = b"".join(struct.pack("<9f", -1, -1, z, 1, -1, z, -1, 1, z) for z in levels)
    (directory / f"{stem}.bin").write_bytes(raw)
    source = directory / f"{stem}.gltf"
    source.write_text(
        json.dumps(
            {
                "asset": {"version": "2.0"},
                "buffers": [{"uri": f"{stem}.bin", "byteLength": len(raw)}],
                "bufferViews": [
                    {"buffer": 0, "byteOffset": 36 * z, "byteLength": 36}
                    for z in range(2)
                ],
                "accessors": [
                    {
                        "bufferView": i,
                        "componentType": 5126,
                        "count": 3,
                        "type": "VEC3",
                        "min": [-1, -1, z],
                        "max": [1, 1, z],
                    }
                    for i, z in enumerate(levels)
                ],
                "materials": [
                    {
                        "pbrMetallicRoughness": {
                            "baseColorFactor": [*BASE, 1],
                            "metallicFactor": METALLIC,
                        },
                        "emissiveFactor": EMISSIVE,
                    },
                    {
                        "alphaMode": "MASK",
                        "doubleSided": True,
                        "pbrMetallicRoughness": {
                            "baseColorFactor": [1, 1, 1, int(blocked)]
                        },
                    },
                ],
                "meshes": [
                    {
                        "primitives": [
                            {"attributes": {"POSITION": z}, "material": z}
                            for z in range(2)
                        ]
                    }
                ],
                "cameras": [
                    {
                        "type": "orthographic",
                        "orthographic": {
                            "xmag": 1,
                            "ymag": 1,
                            "znear": 0,
                            "zfar": 0.0003 if blocked else 5,
                        },
                    },
                    *[
                        {
                            "type": "perspective",
                            "perspective": {
                                "yfov": 2 * math.atan(1 / 3),
                                "znear": 0.1,
                                "zfar": far,
                            },
                        }
                        for far in (3.02, 2.99)
                    ],
                ],
                "nodes": [
                    {"mesh": 0, "translation": [0, 0, offset]},
                    {"camera": 0, "translation": [0, 0, offset + camera_z]},
                    {"camera": 1, "translation": [0, 0, 3]},
                    {"camera": 2, "translation": [0, 0, 3]},
                ],
                "scenes": [{"nodes": [0, 1, 2, 3]}],
                "scene": 0,
            }
        ),
        encoding="utf-8",
    )
    packet = directory / f"{stem}.rayscene"
    compile_packet(compiler, source, packet)
    return packet


def verify_plane(compiler: Path, exe: Path, directory: Path, black: Path) -> None:
    packet = plane(compiler, directory)
    constant = directory / "constant.hdr"
    constant.write_bytes(HDR_HEADER + b"-Y 2 +X 4\n" + bytes((128, 64, 16, 130)) * 8)
    rgb = render(exe, packet, constant, directory / "constant", 5, 5, 16_384, 0, 2)
    radiance: RGB = (2.0, 1.0, 0.25)
    expected = tuple(
        a * (1 - METALLIC) * light + e for a, light, e in zip(BASE, radiance, EMISSIVE)
    )
    # Three strictly interior pixels around world (-0.4,-0.4,0).
    interior = ((1, 3), (1, 2), (2, 3))
    mean = tuple(
        sum(rgb[y][x][c] for x, y in interior) / len(interior) for c in range(3)
    )
    print(f"Constant HDR: mean={mean}, expected={expected}")
    expect_rgb("constant HDR through MASK", mean, expected, 0.02)
    expect_rgb("constant environment background", rgb[1][3], radiance, 1e-6)
    dark = render(exe, packet, black, directory / "emission", 5, 5, 1, 0, 2)
    expect_rgb("emission without lighting", dark[3][1], EMISSIVE, 1e-6)
    expect_rgb("black environment background", dark[1][3], BLACK, 0)
    # This off-axis hit has axial depth 3 but Euclidean distance > 3.02.
    inside = render(exe, packet, black, directory / "inside", 5, 5, 1, 0, 3)
    outside = render(exe, packet, black, directory / "outside", 5, 5, 1, 0, 4)
    expect_rgb("perspective axial depth", inside[3][1], EMISSIVE, 1e-6)
    expect_rgb("clipped to background", outside[3][1], BLACK, 0)
    # A clipped perspective view sees only the asymmetric sky. Looking
    # along -Z, the left/right corners map to columns 2/3, top row is +Y.
    sky = directory / "orientation.hdr"
    sky.write_bytes(
        HDR_HEADER
        + b"-Y 2 +X 4\n"
        + b"".join(
            bytes((32 * x, 64 * y, 128, 129)) for y in range(2) for x in range(4)
        )
    )
    background = render(exe, packet, sky, directory / "sky", 2, 2, 1, 0, 4)
    for y in range(2):
        for x in range(2):
            expect_rgb("sky orientation", background[y][x], ((2 + x) / 4, y / 2, 1), 0)

    blocked = plane(compiler, directory, blocked=True)
    shadow = render(exe, blocked, constant, directory / "shadow", 5, 5, 16_384, 0, 2)
    print(f"Thin shadow: measured={shadow[3][1]}, expected={EMISSIVE}")
    expect_rgb("receiver shadowed by solid MASK", shadow[3][1], EMISSIVE, 0.003)


def verify_instanced_scene(
    exe: Path, packet: Path, hdr: Path, black: Path, directory: Path
) -> None:
    x, y = SOLID_TRIANGLE_PIXEL  # Solid triangle: world (2.4125, 0.4375, 0), normal +Z.
    lit = render(exe, packet, hdr, directory / "instanced-scene-lit", 8, 8, 32_768, 0)
    # L is 0.25 everywhere plus one bright texel spanning polar theta=[pi/4,pi/2]
    # and azimuth phi=[pi/2,3pi/4]. For +Z, (n dot w) dOmega is
    # sin²(theta) sin(phi) dtheta dphi on this entire texel.
    theta_integral = math.pi / 8 + 0.25
    phi_integral = math.sqrt(0.5)
    weight = theta_integral * phi_integral / math.pi
    expected = tuple(
        a * (0.25 + (bright - 0.25) * weight)
        for a, bright in zip((0.25, 0.5, 0.75), (8, 4, 2))
    )
    print(
        f"Solid triangle under bright texel: measured={lit[y][x]}, expected={expected}"
    )
    expect_rgb("solid triangle under bright texel", lit[y][x], expected, 0.012)
    dark = render(exe, packet, black, directory / "instanced-scene-black", 8, 8, 1, 0)
    if any(pixel != BLACK for row in dark for pixel in row):
        raise ValueError("nonblack instanced-scene output under zero environment")

    first, repeated, different = (
        directory / name for name in ("seed", "repeat", "different")
    )
    for output, seed in ((first, 0), (repeated, 0), (different, 2**32 - 1)):
        render(exe, packet, hdr, output, 8, 8, 17, seed)
    for name in ("linear.pfm", "preview.png"):
        if (first / name).read_bytes() != (repeated / name).read_bytes():
            raise ValueError(f"{name} changed with identical seed and inputs")
    if (first / "linear.pfm").read_bytes() == (different / "linear.pfm").read_bytes():
        raise ValueError("different seeds produced identical linear images")


def verify_rejections(exe: Path, packet: Path, hdr: Path, directory: Path) -> None:
    output = directory / "rejected"
    oversized = directory / "oversized.hdr"
    oversized.write_bytes(HDR_HEADER + b"-Y 65536 +X 65536\n")
    truncated = directory / "truncated.hdr"
    truncated.write_bytes(hdr.read_bytes()[:-1])
    invalid_rle = directory / "bad-rle.hdr"
    # Four complete run packets; the first overruns the eight-texel scanline.
    invalid_rle.write_bytes(
        HDR_HEADER
        + b"-Y 1 +X 8\n"
        + bytes((2, 2, 0, 8, 137, 128, 136, 64, 136, 32, 136, 128))
    )
    for source, w, h, spp, seed in (
        (truncated, 8, 8, 1, 0),
        (invalid_rle, 8, 8, 1, 0),
        (oversized, 8, 8, 1, 0),
        (hdr, 0, 8, 1, 0),
        (hdr, 65536, 8, 1, 0),
        (hdr, 8, 8, 0, 0),
        (hdr, 8, 8, 65537, 0),
        (hdr, 8, 8, 1, -1),
        (hdr, 8, 8, 1, 2**32),
    ):
        result = run(exe, packet, source, output, w, h, spp, seed)
        if result.returncode != 1 or not result.stderr.strip() or output.exists():
            raise ValueError(f"expected a clean rejection: {result}")
        if (
            source == invalid_rle
            and "Invalid RGBE RLE packet length" not in result.stderr
        ):
            raise ValueError(f"expected RLE packet length rejection: {result}")
    existing = directory / "instanced-scene-lit"
    before = (existing / "linear.pfm").read_bytes()
    result = run(exe, packet, hdr, existing, 8, 8, 1, 0)
    if result.returncode != 1 or "already exists" not in result.stderr.lower():
        raise ValueError(f"expected rejection of existing output directory: {result}")
    if (existing / "linear.pfm").read_bytes() != before:
        raise ValueError("existing output was overwritten")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("peanut", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        compiler, exe = args.compiler.resolve(), args.peanut.resolve()
        instanced_scene = make_fixture(compiler, directory)
        hdr = directory / "environment.hdr"
        black = directory / "black.hdr"
        black.write_bytes(HDR_HEADER + b"-Y 2 +X 4\n" + bytes(32))
        verify_plane(compiler, exe, directory, black)
        verify_instanced_scene(exe, instanced_scene, hdr, black, directory)
        verify_rejections(exe, instanced_scene, hdr, directory)
    print(
        "RTX environment: analytic Lambert radiance, MASK, outputs, seeds and rejection passed"
    )
