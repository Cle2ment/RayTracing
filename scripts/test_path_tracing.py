"""Small analytic and visibility checks for peanut path."""

from __future__ import annotations

import argparse
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path
from typing import Any, NamedTuple

from PIL import Image
from test_environment import BLACK, HDR_HEADER, RGB, expect_rgb, preview_byte
from test_scene_packet import compile_packet


class Quad(NamedTuple):
    x: float
    z: float
    half: float
    material: dict[str, Any]
    down: bool = False


def material(
    base: RGB, *, metallic: float = 0, roughness: float = 1, **fields: Any
) -> dict[str, Any]:
    return {
        "pbrMetallicRoughness": {
            "baseColorFactor": [*base, 1],
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        },
        **fields,
    }


def make_scene(directory: Path, name: str, *quads: Quad) -> Path:
    source = directory / f"{name}.gltf"
    buffer = directory / f"{name}.bin"
    raw = bytearray()
    views, accessors = [], []
    for i, (x, z, half, _, down) in enumerate(quads):
        lo, hi = x - half, x + half
        corners = [(lo, -half, z), (hi, -half, z), (hi, half, z), (lo, half, z)]
        order = (0, 2, 1, 0, 3, 2) if down else (0, 1, 2, 0, 2, 3)
        views.append({"buffer": 0, "byteOffset": len(raw), "byteLength": 72})
        raw.extend(struct.pack("<18f", *(v for index in order for v in corners[index])))
        accessors.append(
            {
                "bufferView": i,
                "componentType": 5126,
                "count": 6,
                "type": "VEC3",
                "min": [lo, -half, z],
                "max": [hi, half, z],
            }
        )
    buffer.write_bytes(raw)
    doc = {
        "asset": {"version": "2.0"},
        "buffers": [{"uri": buffer.name, "byteLength": len(raw)}],
        "bufferViews": views,
        "accessors": accessors,
        "materials": [quad.material for quad in quads],
        "meshes": [
            {
                "primitives": [
                    {"attributes": {"POSITION": i}, "material": i}
                    for i in range(len(quads))
                ]
            }
        ],
        "cameras": [
            {
                "type": "orthographic",
                # Keep every jittered primary ray close to the analytic point on the receiver.
                # The far plane is closer than the light, but must not clip secondary rays.
                "orthographic": {"xmag": 0.001, "ymag": 0.001, "znear": 0, "zfar": 0.6},
            }
        ],
        "nodes": [{"mesh": 0}, {"camera": 0, "translation": [0, 0, 0.5]}],
        "scenes": [{"nodes": [0, 1]}],
        "scene": 0,
    }
    source.write_text(json.dumps(doc), encoding="utf-8")
    return source


def run(
    exe: Path,
    packet: Path,
    hdr: Path,
    output: Path,
    spp: int,
    seed: int,
    bounces: int,
    batch: int | None = None,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [
            exe,
            "path",
            packet,
            hdr,
            output,
            "1",
            "1",
            str(spp),
            str(seed),
            str(bounces),
            "2",
            *([] if batch is None else [f"--batch-spp={batch}"]),
        ],
        capture_output=True,
        text=True,
        check=False,
        timeout=90,
    )


def render(
    exe: Path,
    packet: Path,
    hdr: Path,
    output: Path,
    *,
    spp: int = 16_384,
    seed: int = 0,
    bounces: int = 1,
    batch: int | None = None,
) -> RGB:
    result = run(exe, packet, hdr, output, spp, seed, bounces, batch)
    if result.returncode or "[cleanup]" in result.stderr:
        raise ValueError(f"{output.name}: {result}")
    if {p.name for p in output.iterdir()} != {"linear.pfm", "preview.png"}:
        raise ValueError(f"{output.name}: expected PFM and PNG")
    pfm = (output / "linear.pfm").read_bytes()
    header = b"PF\n1 1\n-1.0\n"
    if not pfm.startswith(header) or len(pfm) != len(header) + 12:
        raise ValueError(f"{output.name}: invalid little-endian RGB PFM")
    r, g, b = struct.unpack_from("<3f", pfm, len(header))
    rgb = (r, g, b)
    if not all(math.isfinite(c) and c >= 0 for c in rgb):
        raise ValueError(f"{output.name}: invalid linear radiance {rgb}")
    expected = tuple(preview_byte(c) for c in rgb)
    with Image.open(output / "preview.png") as image:
        if image.mode != "RGB" or image.size != (1, 1):
            raise ValueError(f"{output.name}: expected 1x1 RGB preview")
        got = image.getpixel((0, 0))
        if not isinstance(got, tuple) or any(
            abs(a - b) > 1 for a, b in zip(got, expected)
        ):
            raise ValueError(f"{output.name}: preview {got} != {expected}")
    return rgb


WHITE = (1.0, 1.0, 1.0)
LIGHT = (1.0, 0.5, 0.25)


def make_fixtures(directory: Path) -> dict[str, Path]:
    matte = material(WHITE)
    unlit = material(BLACK)
    emitter = material(BLACK, emissiveFactor=LIGHT)
    masked = material(BLACK, emissiveFactor=LIGHT, alphaMode="MASK")
    masked["pbrMetallicRoughness"]["baseColorFactor"][3] = 0
    receiver = Quad(0, 0, 0.5, matte)
    light = Quad(0, 1, 1, emitter, down=True)
    scenes = {
        "direct": (receiver, light),
        "dark-panel": (receiver, Quad(0, 1, 1, unlit, down=True)),
        "occluded": (receiver, Quad(0, 0.75, 1, unlit, down=True), light),
        "back": (receiver, Quad(0, 1, 1, emitter)),
        "two-sided": (receiver, Quad(0, 1, 1, {**emitter, "doubleSided": True})),
        "masked": (receiver, Quad(0, 1, 1, masked, down=True)),
        "mirror": (Quad(0, 0, 0.5, material(WHITE, metallic=1, roughness=0.05)),),
        "black": (Quad(0, 0, 0.5, unlit),),
        # The emissive boundary bisects the one-pixel orthographic footprint.
        "edge": (Quad(0.25, 0, 0.25, material(BLACK, emissiveFactor=WHITE)),),
        "relay": (
            Quad(0, 0, 8, material((0.5, 0.5, 0.5), metallic=1, roughness=0.05)),
            Quad(
                0,
                1,
                8,
                material(
                    (0.5, 0.5, 0.5), metallic=1, roughness=0.05, emissiveFactor=WHITE
                ),
                down=True,
            ),
        ),
        # A coplanar emitter cannot light the receiver directly. Both face
        # the underside of a large diffuse relay, which only helps at depth 2.
        "indirect": (
            receiver,
            Quad(1.5, 0, 0.75, material(BLACK, emissiveFactor=WHITE)),
            Quad(0.75, 1, 2, matte, down=True),
        ),
    }
    fixtures = {
        name: make_scene(directory, name, *quads) for name, quads in scenes.items()
    }
    # At 1e6 a world-space float step is 1/16, comparable to the whole light
    # or much larger than the width of the pixel being jittered.
    for name, base, shift, scale in (
        ("shifted", "direct", (1e6, 1e6, 0), 0.0625),
        ("raised", "direct", (0, 0, 1e6), 0.125),
        ("edge-shift", "edge", (1e6, 0, 0), 1),
    ):
        doc = json.loads(fixtures[base].read_text(encoding="utf-8"))
        doc["nodes"][0].update(translation=shift, scale=[scale] * 3)
        x, y, z = shift
        doc["nodes"][1]["translation"] = [x, y, z + scale * 0.5]
        fixtures[name] = directory / f"{name}.gltf"
        fixtures[name].write_text(json.dumps(doc), encoding="utf-8")
    return fixtures


def check_convergence(
    exe: Path, packet: Path, hdr: Path, directory: Path, reference: float
) -> None:
    # Preselected, paired seeds on a fixed one-pixel fixture. A convergence
    # regression test, not a confidence interval or a proof of unbiasedness.
    rms = []
    for spp in (256, 16_384):
        errors = []
        for seed in range(1, 9):
            value = render(
                exe, packet, hdr, directory / f"mis-{seed}-{spp}", spp=spp, seed=seed
            )
            errors.append(value[0] - reference)
        bias = math.fsum(errors) / len(errors)
        rms.append(math.sqrt(math.fsum(e * e for e in errors) / len(errors)))
        print(f"MIS 8 seeds at {spp} SPP: mean error={bias:.7f}, RMSE={rms[-1]:.7f}")
        if spp == 16_384 and (abs(bias) > 0.005 or rms[-1] > 0.01):
            raise ValueError(f"high-SPP errors exceed analytic tolerance: {errors}")
    if rms[1] >= rms[0]:
        raise ValueError(f"higher SPP did not reduce the multi-seed error: {rms}")


def verify_light_strata(compiler: Path, exe: Path, directory: Path) -> None:
    # At 2 SPP one of two equal panels faces the receiver. For longer
    # prefixes the first two panels together have one panel's average
    # power. They occupy (1 + 1/1024)/N of the CDF, not 2/N as they would
    # under uniform index selection. The fixed seed avoids the narrow fringe.
    black = directory / "black.hdr"
    half = 1 / 256
    receiver = Quad(0, 0, 0.5, material(WHITE))
    for count in (2, 4, 8, 16):
        powers = [0.5] * count
        if count >= 4:
            powers[:4] = [0.25, 0.25, 0.75, 0.75]
        visible = 1 if count == 2 else 2
        panels = [
            Quad(
                i / 32,
                1,
                half,
                material(BLACK, emissiveFactor=(p, p, p)),
                down=i < visible,
            )
            for i, p in enumerate(powers)
        ]
        source = make_scene(directory, f"strata-{count}", receiver, *panels)
        packet = source.with_suffix(".rayscene")
        compile_packet(compiler, source, packet)
        rgb = render(
            exe, packet, black, directory / f"prefix-{count}", spp=count, batch=3
        )
        # Each prefix visits the visible interval once. These tiny panels at unit
        # distance are nearly normal to the ray: use the normal-incidence GGX
        # limit from the quadrature below, with ample margin for jitter.
        expected = (0.96**2 + 0.04 / 4) * (2 * half) ** 2 * 0.5 / math.pi
        if any(abs(channel / expected - 1) > 0.01 for channel in rgb):
            raise ValueError(
                f"{count} SPP: expected one visible light sample, got {rgb}"
            )
    print("Stratified light prefixes: 2, 4, 8 and 16 SPP passed")


def verify(compiler: Path, exe: Path, directory: Path) -> None:
    packets = {}
    for name, source in make_fixtures(directory).items():
        packets[name] = packet = source.with_suffix(".rayscene")
        compile_packet(compiler, source, packet)
    black = directory / "black.hdr"
    white = directory / "white.hdr"
    black.write_bytes(HDR_HEADER + b"-Y 2 +X 4\n" + bytes(32))
    white.write_bytes(HDR_HEADER + b"-Y 2 +X 4\n" + bytes((128, 128, 128, 129)) * 8)

    lit = render(exe, packets["direct"], black, directory / "lit", spp=32_768)
    # Independent midpoint quadrature over one quadrant of the unit-height square.
    # For roughness 1 and normal view, GGX D=1/pi and G=2*mu/(1+mu).
    n = 128
    total = 0.0
    for i in range(n):
        for j in range(n):
            x, y = (i + 0.5) / n, (j + 0.5) / n
            mu = 1 / math.sqrt(1 + x * x + y * y)
            half = math.sqrt((1 + mu) / 2)
            diffuse = 0.96**2 * (1 - (1 - mu) ** 5)
            specular = (0.04 + 0.96 * (1 - half) ** 5) / (2 * (1 + mu))
            total += (diffuse + specular) * mu**4
    reference = 4 * total / (math.pi * n**2)
    expect_rgb(
        "front emitter (GGX reference)", lit, tuple(reference * c for c in LIGHT), 0.01
    )
    check_convergence(exe, packets["direct"], black, directory, reference)
    edge_shift = render(
        exe, packets["edge-shift"], black, directory / "edge-shift", spp=4096
    )
    print(f"Translated edge: {edge_shift}")
    for name in ("shifted", "raised"):
        shifted = render(exe, packets[name], black, directory / name, spp=32_768)
        print(f"{name} light: {shifted}, reference={reference}")
        expect_rgb(name, shifted, tuple(reference * c for c in LIGHT), 0.01)
    expect_rgb("translated edge", edge_shift, (0.5,) * 3, 0.035)
    # Same opaque footprint. Environment and emitter contributions must add.
    sky = render(exe, packets["dark-panel"], white, directory / "sky", spp=32_768)
    both = render(exe, packets["direct"], white, directory / "both", spp=32_768)
    if min(sky) < 0.1:
        raise ValueError(f"missing unoccluded environment: {sky}")
    expect_rgb("sky plus emitter", both, tuple(s + l for s, l in zip(sky, lit)), 0.015)
    for name in ("occluded", "back", "masked", "black"):
        got = render(exe, packets[name], black, directory / f"out-{name}", spp=4096)
        expect_rgb(name, got, BLACK, 0)
    double = render(exe, packets["two-sided"], black, directory / "double", spp=32_768)
    expect_rgb("back of double-sided emitter", double, lit, 0.035)
    mirror = render(exe, packets["mirror"], white, directory / "metal")
    expect_rgb("white metal in constant white environment", mirror, WHITE, 0.03)
    one = render(exe, packets["indirect"], black, directory / "one")
    two = render(exe, packets["indirect"], black, directory / "two", bounces=2)
    expect_rgb("coplanar light at depth 1", one, BLACK, 0)
    if min(two) <= 0.01:
        raise ValueError(f"diffuse relay at depth 2 should be visibly lit: {two}")

    edge = render(exe, packets["edge"], black, directory / "edge", spp=4096)
    expect_rgb("subpixel edge", edge, (0.5, 0.5, 0.5), 0.035)
    # Near-normal metal reflects about 1/2 at each bounce. The odd bounces
    # reach the emitting mirror; bounces 3 and 5 require roulette compensation.
    relay = render(
        exe, packets["relay"], black, directory / "relay", spp=16384, bounces=5
    )
    expect_rgb("roulette mirror relay", relay, (0.65625,) * 3, 0.02)
    split = render(
        exe,
        packets["relay"],
        black,
        directory / "split",
        spp=16384,
        bounces=5,
        batch=97,
    )
    expect_rgb("non-divisor sample batch", split, relay, 0)
    print(f"Subpixel edge={edge}, 5-bounce relay={relay}, split={split}")

    first, repeat, changed = (
        directory / name for name in ("seed", "repeat", "changed")
    )
    for output, seed in ((first, 0), (repeat, 0), (changed, 2**32 - 1)):
        render(exe, packets["direct"], black, output, spp=17, seed=seed)
    split = directory / "split-seed"
    render(exe, packets["direct"], black, split, spp=17, seed=0, batch=3)
    for name in ("linear.pfm", "preview.png"):
        if (first / name).read_bytes() != (repeat / name).read_bytes():
            raise ValueError(f"{name} changed with identical seed and inputs")
        if (first / name).read_bytes() != (split / name).read_bytes():
            raise ValueError(f"{name} changed across triangle light sample batches")
    if (first / "linear.pfm").read_bytes() == (changed / "linear.pfm").read_bytes():
        raise ValueError("different seeds produced identical linear radiance")
    output = directory / "rejected"
    for bounces in (0, 33):
        result = run(exe, packets["direct"], black, output, 1, 0, bounces)
        if (
            result.returncode != 1
            or "bounce" not in result.stderr.lower()
            or output.exists()
        ):
            raise ValueError(f"expected rejection of BOUNCES={bounces}: {result}")
    for batch in (0, 513):
        result = run(exe, packets["direct"], black, output, 1, 0, 1, batch)
        if result.returncode != 1 or "batch" not in result.stderr or output.exists():
            raise ValueError(f"expected rejection of batch {batch}: {result}")
    print(
        f"RTX path: direct={lit}, double-sided={double}, metal={mirror}, depth-2={two}"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path)
    parser.add_argument("peanut", type=Path)
    parser.add_argument("--require-stratified", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.assets.resolve(), args.peanut.resolve(), Path(tmp))
        if args.require_stratified:
            verify_light_strata(args.assets.resolve(), args.peanut.resolve(), Path(tmp))
