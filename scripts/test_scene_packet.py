"""Compile the real P0 fixture with Rust and check the native reader without a GPU."""

import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def compile_packet(compiler, source, destination):
    subprocess.run([compiler, "compile", source, destination], check=True, timeout=60)


def make_fixture(compiler, directory):
    subprocess.run(
        [sys.executable, "-B", ROOT / "test/fixtures/p0/generate.py", directory],
        check=True,
        timeout=30,
    )
    scene = directory / "double.rayscene"
    compile_packet(compiler, directory / "double_instance.glb", scene)
    return scene


def verify(compiler, cxx, directory):
    scene = make_fixture(compiler, directory)
    check = directory / "check.exe"
    subprocess.run(
        [
            cxx,
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            ROOT / "verification/scene_packet.cpp",
            ROOT / "RayTracing/optix/ScenePacket.cpp",
            "-o",
            check,
        ],
        check=True,
        timeout=120,
    )
    subprocess.run([check, scene], check=True, timeout=30)
    data = scene.read_bytes()
    damaged = directory / "bad.rayscene"
    # Accepted by Rust with a double-precision norm, outside tolerance after f32 rounding.
    edge = bytearray(data)
    struct.pack_into("<3f", edge, 168, 0.00025, 0, 0.9995)
    damaged.write_bytes(edge)
    subprocess.run([check, damaged], check=True, timeout=30)

    def reject(payload, message):
        damaged.write_bytes(payload)
        result = subprocess.run(
            [check, damaged], capture_output=True, text=True, check=False, timeout=15
        )
        if result.returncode != 1 or message not in result.stderr:
            raise RuntimeError(f"expected {message}, got {result}")

    reject(data[:-1], "Truncated")
    reject(data + b"!", "Trailing")
    # Two equal rows, but expanding the determinant in f32 gives 2**-26.
    bad = bytearray(data)
    struct.pack_into("<12f", bad, 400, 1, 1, 1, 0, 1, 1, 1, 0, 0, 2**-26, 1, 0)
    reject(bad, "Singular")
    # V1 header, mesh counts, 6 positions, 2 triangles, then 2 attribute blocks.
    for offset, value, message in [
        (0, 0, "Unsupported"),
        (8, 2, "Unsupported"),
        (12, 0xFFFFFFFF, "Invalid scene count"),
        (32, 4000001, "Invalid scene count"),
        (44, 0x7FC00000, "Non-finite"),
        (116, 3, "outside primitive"),
        (148, 42, "Invalid material"),
        (152, 8, "Invalid scene count"),
        (396, 1, "Invalid scene count"),
        (400, 0, "Singular"),
        (452, 1, "duplicate object ID"),
    ]:
        bad = bytearray(data)
        struct.pack_into("<I", bad, offset, value)
        reject(bad, message)
    print("Rust/C++ scene packet: P0 attributes and 14 corruption checks passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.compiler.resolve(), args.cxx, Path(tmp))
