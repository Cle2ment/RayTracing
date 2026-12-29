"""Check instanced-scene pixels in the diagnostic PNGs and test camera clipping."""

import argparse
import json
import struct
import subprocess
import tempfile
from pathlib import Path

from PIL import Image
from test_scene_packet import compile_packet, make_fixture


def render(exe, scene, folder, width, height, *camera, error=None):
    result = subprocess.run(
        [exe, "diagnose", scene, folder, str(width), str(height), *camera],
        capture_output=True,
        text=True,
        timeout=90,
        check=False,
    )
    if error:
        if result.returncode != 1 or error not in result.stderr:
            raise ValueError(result)
    elif (
        result.returncode
        or "GAS=1 IAS=2" not in result.stderr
        or "[cleanup]" in result.stderr
    ):
        raise ValueError(result)
    return result


def pixel(folder, name, xy, want, size=(132, 110)):
    with Image.open(folder / f"{name}.png") as image:
        if image.size != size or image.mode != "RGB":
            raise ValueError((image.size, image.mode))
        rgb = image.getpixel(xy)
        tolerance = 0 if name == "depth" else 1
        if not isinstance(rgb, tuple) or any(
            abs(a - b) > tolerance for a, b in zip(rgb, want)
        ):
            raise ValueError(f"{name} pixel {xy}: got {rgb}, expected {want}")


def camera_fixture(compiler, directory):
    data = (directory / "double_instance.glb").read_bytes()
    length = struct.unpack_from("<I", data, 12)[0]
    doc = json.loads(data[20 : 20 + length])
    doc["cameras"] = [
        {"type": "perspective", "perspective": {"yfov": 1, "znear": 0.1, "zfar": 10}},
        {
            "type": "orthographic",
            "orthographic": {"xmag": 1, "ymag": 1, "znear": 0, "zfar": 1},
        },
        {
            "type": "orthographic",
            "orthographic": {"xmag": 1, "ymag": 1, "znear": 0, "zfar": 5},
        },
        {
            "type": "orthographic",
            "orthographic": {"xmag": 1, "ymag": 1, "znear": 2.1, "zfar": 5},
        },
    ]
    for i in range(len(doc["cameras"])):
        doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
        doc["nodes"].append({"camera": i, "translation": [0.25, 0.25, 2]})
    doc["buffers"][0]["uri"] = "mesh.bin"
    (directory / "mesh.bin").write_bytes(data[28 + length :])
    source = directory / "camera.gltf"
    source.write_text(json.dumps(doc), encoding="utf-8")
    packet = directory / "camera.rayscene"
    compile_packet(compiler, source, packet)
    return packet


def verify(compiler, exe, directory):
    packet = make_fixture(compiler, directory)
    out = directory / "auto"
    render(exe, packet, out, 132, 110)
    # Orthographic bounds [-1.3,5.3] x [-0.25,5.25], 0.05 m per pixel.
    identity_pixel = (30, 100)  # World (0.225,0.225,0).
    mirrored_pixel = (115, 50)  # Mirrored instance, world (4.475,2.725,-2).
    for name in ("normal", "geometric"):
        pixel(out, name, identity_pixel, (128, 128, 255))
    pixel(out, "geometric", mirrored_pixel, (128, 128, 0))
    pixel(out, "normal", mirrored_pixel, (128, 128, 255))
    pixel(out, "barycentric", identity_pixel, (140, 57, 57))
    pixel(out, "uv", identity_pixel, (57, 57, 0))
    pixel(out, "depth", identity_pixel, (255, 255, 255))
    pixel(out, "depth", mirrored_pixel, (1, 1, 1))
    pixel(out, "depth", (0, 0), (0, 0, 0))
    pixel(out, "albedo", identity_pixel, (128, 128, 128))
    pixel(out, "albedo", (38, 100), (255, 0, 0))
    pixel(out, "albedo", (30, 92), (0, 255, 0))
    pixel(out, "albedo", (70, 100), (137, 188, 225))
    for name, point in [("material", (70, 100)), ("instance", mirrored_pixel)]:
        pixel(out, name, identity_pixel, (158, 55, 121))
        pixel(out, name, point, (60, 110, 242))
    render(exe, packet, out, 132, 110, error="already exists")
    render(exe, packet, directory / "large", 8192, 8192, error="resolution")
    cam = camera_fixture(compiler, directory)
    for i in ("4", "6"):
        folder = directory / i
        render(exe, cam, folder, 33, 33, i)
        pixel(folder, "uv", (16, 16), (64, 64, 0), (33, 33))
        # Six pixels off-axis: perspective spans 2*tan(0.5) at z=0, ortho spans 1.
        red = 165 if i == "4" else 156
        pixel(folder, "uv", (22, 16), (red, 64, 0), (33, 33))
    render(exe, cam, directory / "near", 33, 33, "7", error="No visible surfaces")
    render(exe, cam, directory / "clipped", 33, 33, "5", error="No visible surfaces")
    render(exe, cam, directory / "unknown", 33, 33, "42", error="Camera object ID")
    print(
        "RTX diagnostic images: 8 channels, projection, clipping and rejection checks passed"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.compiler.resolve(), args.exe.resolve(), Path(tmp))
