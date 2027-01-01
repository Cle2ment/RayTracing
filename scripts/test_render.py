"""Check render's scene-linear EXR, AOVs and display-only preview."""

from __future__ import annotations

import argparse
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image
from test_environment import BLACK, HDR_HEADER, preview_byte
from test_path_tracing import Quad, make_fixtures, make_scene, material
from test_scene_packet import compile_packet, make_fixture

RGB = ("R", "G", "B")
COLOR_AOVS = ("albedo", "direct", "indirect", "emission")
ID_CHANNELS = {"material.ID", "object.low", "object.high"}
FLOAT_AOVS = {f"{aov}.{c}" for aov in COLOR_AOVS for c in RGB} | {
    "normal.X",
    "normal.Y",
    "normal.Z",
    "Z",
}
OBJECT_ID = 0x12345678_89ABCDEF
ALBEDO = (0.25, 0.5, 0.75)


def fixture(directory: Path) -> Path:
    source = make_scene(
        directory,
        "coverage",
        Quad(-1, 0, 0.55, material(ALBEDO, emissiveFactor=(1, 0.25, 0.5))),
        Quad(1, 0, 0.55, material(BLACK)),
    )
    doc = json.loads(source.read_text(encoding="utf-8"))
    doc["cameras"][0] = {
        "type": "perspective",
        "perspective": {"yfov": 2 * math.atan(0.75), "znear": 0.125, "zfar": 2.05},
    }
    doc["nodes"][1]["translation"] = [0, 0.2, 2]

    # A second camera sees only sky. At longitude 202.5 degrees and
    # colatitude 67.5 degrees, it sees the bright HDR texel after +90 rotation.
    phi, theta = map(math.radians, (202.5, 67.5))
    forward = (
        math.sin(theta) * math.cos(phi),
        math.cos(theta),
        math.sin(theta) * math.sin(phi),
    )
    right = (-math.sin(phi), 0, math.cos(phi))
    up = (
        -math.cos(theta) * math.cos(phi),
        math.sin(theta),
        -math.cos(theta) * math.sin(phi),
    )
    doc["cameras"].append(
        {
            "type": "orthographic",
            "orthographic": {"xmag": 1, "ymag": 1, "znear": 0, "zfar": 1},
        }
    )
    doc["nodes"].append(
        {
            "camera": 1,
            "matrix": [*right, 0, *up, 0, *(-c for c in forward), 0, 0, 0, 10, 1],
        }
    )
    doc["nodes"].append({"camera": 1, "translation": [0, 0, 10]})
    doc["scenes"][0]["nodes"].extend([2, 3])
    source.write_text(json.dumps(doc), encoding="utf-8")
    return source


def command(*arguments: str | Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        arguments, capture_output=True, encoding="utf-8", check=False, timeout=90
    )


def success(result: subprocess.CompletedProcess[str]) -> None:
    if result.returncode or "[cleanup]" in result.stderr:
        raise ValueError(f"render failed: {result}")


def run(
    exe: Path, scene: Path, hdr: Path, output: Path, *options: str | Path
) -> subprocess.CompletedProcess[str]:
    return command(
        exe, "render", scene, "--environment", hdr, "--output", output, *options
    )


def read_exr(path: Path, size: tuple[int, int], *, aovs: bool) -> dict[str, np.ndarray]:
    import OpenEXR

    with OpenEXR.File(str(path), separate_channels=True) as image:
        planes = {
            name: channel.pixels.copy() for name, channel in image.channels().items()
        }
    expected = set(RGB) | (FLOAT_AOVS | ID_CHANNELS if aovs else set())
    if set(planes) != expected:
        raise ValueError(f"{path.name}: unexpected channels {sorted(planes)}")
    width, height = size
    for name, plane in planes.items():
        dtype = np.uint32 if name in ID_CHANNELS else np.float32
        if plane.shape != (height, width) or plane.dtype != dtype:
            raise ValueError(
                f"{path.name}: {name} has shape {plane.shape}, dtype {plane.dtype}"
            )
    return planes


def colors(planes: dict[str, np.ndarray], layer: str = "") -> np.ndarray:
    return np.stack([planes[f"{layer}.{c}" if layer else c] for c in RGB], axis=-1)


def read_pfm(path: Path, width: int, height: int) -> np.ndarray:
    header = f"PF\n{width} {height}\n-1.0\n".encode("ascii")
    data = path.read_bytes()
    if not data.startswith(header) or len(data) != len(header) + width * height * 12:
        raise ValueError(f"{path.name}: unexpected little-endian RGB PFM")
    return np.frombuffer(data, dtype="<f4", offset=len(header)).reshape(
        height, width, 3
    )[::-1]


def preview(path: Path, linear: np.ndarray, ev: float) -> np.ndarray:
    with Image.open(path) as image:
        if image.mode != "RGB" or image.size != linear.shape[1::-1]:
            raise ValueError(f"{path.name}: unexpected preview size or mode")
        data = np.asarray(image)
    expected = np.array([preview_byte(float(c) * 2**ev) for c in linear.flat])
    np.testing.assert_allclose(data, expected.reshape(data.shape), atol=1, rtol=0)
    return data


def equal(
    actual: np.ndarray, expected: np.ndarray | tuple | float, atol: float = 1e-6
) -> None:
    np.testing.assert_allclose(actual, expected, atol=atol, rtol=0)


def verify_sum(planes: dict[str, np.ndarray]) -> None:
    equal(
        colors(planes),
        sum(colors(planes, layer) for layer in ("direct", "indirect", "emission")),
    )


def verify_coverage(exe: Path, scene: Path, black: Path, directory: Path) -> None:
    legacy = directory / "path"
    success(
        command(
            exe,
            "path",
            scene,
            black,
            legacy,
            "5",
            "3",
            "31",
            "19",
            "1",
            "2",
            "--batch-spp=7",
        )
    )
    expected = read_pfm(legacy / "linear.pfm", 5, 3)
    if not np.any(expected[2] > 0) or np.any(expected[0]):
        raise ValueError("fixture must distinguish top and bottom PFM rows")

    output, png = directory / "coverage.exr", directory / "coverage.png"
    options = (
        "--camera",
        "2",
        "--width",
        "5",
        "--height",
        "3",
        "--samples",
        "31",
        "--seed",
        "19",
        "--bounces",
        "1",
        "--batch-spp",
        "7",
    )
    success(run(exe, scene, black, output, *options, "--preview", png, "--aovs"))
    planes = read_exr(output, (5, 3), aovs=True)
    linear = colors(planes)
    equal(linear, expected)
    image = preview(png, linear, 0)
    verify_sum(planes)
    equal(colors(planes, "emission"), linear)
    equal(colors(planes, "direct"), 0)
    equal(colors(planes, "indirect"), 0)

    # Off-axis hit at z=0: camera depth is 2, not ray length or near-relative.
    np.testing.assert_array_equal(
        planes["material.ID"][1], (0xFFFFFFFF, 0, 0xFFFFFFFF, 1, 0xFFFFFFFF)
    )
    hits = np.zeros((3, 5), dtype=bool)
    hits[1, [1, 3]] = True
    equal(planes["Z"][hits], 2)
    np.testing.assert_array_equal(
        planes["object.low"], np.where(hits, OBJECT_ID & 0xFFFFFFFF, 0)
    )
    np.testing.assert_array_equal(
        planes["object.high"], np.where(hits, OBJECT_ID >> 32, 0)
    )
    equal(colors(planes, "albedo")[1, 1], ALBEDO)
    equal(np.array([planes[f"normal.{c}"][1, 1] for c in "XYZ"]), (0, 0, 1))

    exposed, bright = directory / "exposure.exr", directory / "exposure.png"
    success(
        run(
            exe, scene, black, exposed, *options, "--preview", bright, "--exposure", "2"
        )
    )
    reloaded = colors(read_exr(exposed, (5, 3), aovs=False))
    np.testing.assert_array_equal(reloaded, linear)
    if np.array_equal(preview(bright, reloaded, 2), image):
        raise ValueError("positive exposure did not affect the preview")


def verify_sky(exe: Path, scene: Path, hdr: Path, directory: Path) -> None:
    options = (
        "--camera",
        "3",
        "--width",
        "1",
        "--height",
        "1",
        "--samples",
        "1",
        "--aovs",
    )
    for name, controls, expected in (
        ("sky", (), (0.25, 0.25, 0.25)),
        ("rotated", ("--rotation", "90"), (8, 4, 2)),
        ("intensity", ("--rotation", "90", "--intensity", "2"), (16, 8, 4)),
    ):
        output = directory / f"{name}.exr"
        success(run(exe, scene, hdr, output, *options, *controls))
        planes = read_exr(output, (1, 1), aovs=True)
        equal(colors(planes)[0, 0], expected)
        equal(colors(planes, "emission")[0, 0], expected)
        verify_sum(planes)

    # Exact -Z rotated back by 90 degrees must land on the +X seam, not the last column.
    seam = directory / "seam.hdr"
    seam.write_bytes(
        HDR_HEADER + b"-Y 1 +X 4\n" + bytes([128, 64, 32, 129]) + bytes(12)
    )
    output = directory / "seam.exr"
    success(
        run(
            exe, scene, seam, output, "--camera", "4", *options[2:], "--rotation", "-90"
        )
    )
    equal(colors(read_exr(output, (1, 1), aovs=True))[0, 0], (1, 0.5, 0.25))

    # A sky miss traces one primary per sample plus one center ray per AOV pixel.
    repeat = directory / "repeat.exr"
    result = run(
        exe,
        scene,
        seam,
        repeat,
        "--camera",
        "4",
        "--width",
        "3",
        "--height",
        "2",
        "--samples",
        "7",
        "--rotation",
        "-90",
        "--batch-spp",
        "3",
        "--aovs",
        "--benchmark",
        "2",
    )
    success(result)
    (metrics,) = [
        json.loads(line[6:])
        for line in result.stdout.splitlines()
        if line.startswith("BENCH ")
    ]
    if metrics["rays"] != 6 * (7 + 1) or len(metrics["frames_ms"]) != 3:
        raise ValueError(f"wrong per-frame counters: {metrics}")
    equal(colors(read_exr(repeat, (3, 2), aovs=True))[:, :, 0], 1)


def verify_scattering(exe: Path, scene: Path, black: Path, layer: str) -> None:
    output = scene.with_suffix(".exr")
    bounces = "1" if layer == "direct" else "2"
    success(
        run(
            exe,
            scene,
            black,
            output,
            "--camera",
            "2",
            "--width",
            "1",
            "--height",
            "1",
            "--samples",
            "8192",
            "--bounces",
            bounces,
            "--aovs",
        )
    )
    planes = read_exr(output, (1, 1), aovs=True)
    equal(colors(planes, "indirect" if layer == "direct" else "direct"), 0)
    equal(colors(planes, "emission"), 0)
    if not np.all(colors(planes, layer) > 0.01):
        raise ValueError(f"missing {layer} contribution")
    verify_sum(planes)
    legacy = scene.with_suffix(".path")
    success(
        command(exe, "path", scene, black, legacy, "1", "1", "8192", "0", bounces, "2")
    )
    np.testing.assert_array_equal(colors(planes), read_pfm(legacy / "linear.pfm", 1, 1))


def verify_tile_storage(exe: Path, scene: Path, black: Path, directory: Path) -> None:
    # Keep the entire frame in one tile for both runs. Only the second run
    # needs persistent double-precision RGB and three RGB AOV sums.
    peaks = []
    workspaces = []
    for batch in ("2", "1"):
        result = run(
            exe,
            scene,
            black,
            directory / f"storage-{batch}.exr",
            "--width",
            "128",
            "--height",
            "128",
            "--samples",
            "2",
            "--batch-spp",
            batch,
            "--aovs",
            "--benchmark",
            "1",
        )
        success(result)
        (metrics,) = [
            json.loads(line[6:])
            for line in result.stdout.splitlines()
            if line.startswith("BENCH ")
        ]
        peaks.append(metrics["peak_bytes"])
        memory = metrics["device_memory"]
        parts = (
            "geometry",
            "gas",
            "ias",
            "material",
            "texture",
            "environment",
            "emitter",
            "pipeline",
            "frame",
            "workspace",
        )
        if any(type(v) is not int or v < 0 for v in memory.values()):
            raise ValueError(f"invalid device memory counter: {memory}")
        resident = sum(memory[f"{key}_bytes"] for key in parts)
        if not (
            resident == memory["resident_bytes"] <= metrics["peak_bytes"]
            and memory["accel_build_temporary_peak_bytes"] > 0
            and memory["texture_bytes"] == 0
            and all(memory[f"{key}_bytes"] for key in parts if key != "texture")
        ):
            raise ValueError(f"inconsistent device memory accounting: {metrics}")
        workspaces.append(memory["workspace_bytes"])
    extra = 128 * 128 * (3 + 9) * 8
    if peaks[1] - peaks[0] != extra or workspaces[1] - workspaces[0] != extra:
        raise ValueError(f"unexpected single/multi-batch tile storage: {peaks}")


def verify_tiling(exe: Path, scene: Path, black: Path, directory: Path) -> None:
    # 65² crosses the 4096-pixel launch limit only at the larger batch size.
    images = []
    for batch in ("32", "16"):
        output = directory / f"{scene.stem}-batch-{batch}.exr"
        success(
            run(
                exe,
                scene,
                black,
                output,
                "--camera",
                "2",
                "--width",
                "65",
                "--height",
                "65",
                "--samples",
                "32",
                "--bounces",
                "32",
                "--batch-spp",
                batch,
                "--aovs",
            )
        )
        images.append(read_exr(output, (65, 65), aovs=True))
    for channel, first in images[0].items():
        np.testing.assert_array_equal(first, images[1][channel], err_msg=channel)


def rejection(result: subprocess.CompletedProcess[str], diagnostic: str) -> None:
    if result.returncode != 1 or diagnostic.lower() not in result.stderr.lower():
        raise ValueError(f"expected {diagnostic!r} failure: {result}")


def verify_rejections(exe: Path, scene: Path, black: Path, directory: Path) -> None:
    output = directory / "rejected.exr"
    for option, value, diagnostic in (
        ("--width", "0", "width"),
        ("--bounces", "33", "bounce"),
        ("--benchmark", "101", "benchmark"),
        ("--batch-spp", "0", "batch"),
        ("--exposure", "nan", "exposure"),
        ("--intensity", "-1", "intensity"),
        ("--rotation", "inf", "rotation"),
    ):
        rejection(run(exe, scene, black, output, option, value), diagnostic)
    rejection(run(exe, scene, black, output, "--not-a-flag"), "not-a-flag")
    bad = directory / "bad.hdr"
    bad.write_bytes(b"not a Radiance file\n")
    rejection(run(exe, scene, bad, output), "RGBE")
    if output.exists():
        raise ValueError("failed render left an EXR behind")

    exr, png = directory / "coverage.exr", directory / "coverage.png"
    before = exr.read_bytes(), png.read_bytes()
    rejection(run(exe, scene, black, exr), "exist")
    rejection(run(exe, scene, black, output, "--preview", png), "exist")
    if output.exists() or (exr.read_bytes(), png.read_bytes()) != before:
        raise ValueError("no-clobber failure changed output files")


def verify(compiler: Path, exe: Path, directory: Path) -> None:
    source = fixture(directory)
    scene = source.with_suffix(".rayscene")
    compile_packet(compiler, source, scene)
    # v1: header + mesh counts + positions, indices and headers for two quads.
    object_offset = 32 + 12 + 2 * (72 + 24 + 16)
    data = bytearray(scene.read_bytes())
    if struct.unpack_from("<QI", data, object_offset) != (1, 0):
        raise ValueError("unexpected fixture object record")
    struct.pack_into("<Q", data, object_offset, OBJECT_ID)
    scene.write_bytes(data)

    make_fixture(compiler, directory)
    black = directory / "zero.hdr"
    black.write_bytes(HDR_HEADER + b"-Y 2 +X 4\n" + bytes(32))
    fixtures = make_fixtures(directory)
    verify_coverage(exe, scene, black, directory)
    verify_sky(exe, scene, directory / "environment.hdr", directory)
    for layer in ("direct", "indirect"):
        packet = fixtures[layer].with_suffix(".rayscene")
        compile_packet(compiler, fixtures[layer], packet)
        verify_scattering(exe, packet, black, layer)
    verify_tiling(exe, scene, black, directory)
    verify_tiling(exe, fixtures["direct"].with_suffix(".rayscene"), black, directory)
    verify_tile_storage(exe, scene, black, directory)
    verify_rejections(exe, scene, black, directory)
    print(
        "RTX render: EXR/PFM parity, AOVs, preview exposure, HDR controls and rejections passed"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path)
    parser.add_argument("peanut", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.assets.resolve(), args.peanut.resolve(), Path(tmp))
