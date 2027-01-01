"""Generate deterministic RAYSCENE v1, Radiance RGBE and optional GLB CPU fixtures."""

import argparse
import json
import math
import struct
from pathlib import Path


def write_grid(path, side):
    vertices = side * side
    triangles = 2 * (side - 1) ** 2

    # Height and slopes of an undulating surface over [0, 1]².
    def wave(t, cycles):
        phase = math.tau * cycles * t
        return math.sin(phase), math.tau * cycles * math.cos(phase)

    uv = [i / (side - 1) for i in range(side)]
    x_wave = [wave(u, 3) for u in uv]
    y_wave = [wave(v, 2) for v in uv]
    amplitude = 1 / 32
    with path.open("xb") as out:
        out.write(
            struct.pack("<8s9I", b"RAYSCENE", 1, 1, 1, 0, 0, 0, vertices, triangles, 1)
        )
        for v, (sy, _) in zip(uv, y_wave):
            for u, (sx, _) in zip(uv, x_wave):
                out.write(struct.pack("<3f", u - 0.5, v - 0.5, amplitude * sx * sy))
        for y in range(side - 1):
            for x in range(side - 1):
                i = y * side + x
                out.write(
                    struct.pack(
                        "<6I", i, i + 1, i + side, i + 1, i + side + 1, i + side
                    )
                )

        out.write(struct.pack("<4I", vertices, triangles, 0xFFFFFFFF, 7))
        for sy, dy in y_wave:
            for sx, dx in x_wave:
                du, dv = amplitude * dx * sy, amplitude * sx * dy
                scale = 1 / math.sqrt(1 + du * du + dv * dv)
                out.write(struct.pack("<3f", -du * scale, -dv * scale, scale))
        for sy, _ in y_wave:
            for _, dx in x_wave:
                du = amplitude * dx * sy
                scale = 1 / math.sqrt(1 + du * du)
                out.write(struct.pack("<4f", scale, 0, du * scale, 1))
        for v in uv:
            for u in uv:
                out.write(struct.pack("<2f", u, v))

        identity = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
        out.write(struct.pack("<QI12fI", 1, 0, *identity, 0))


def write_sky(path, width):
    height = width // 2
    marker = bytes((2, 2, width >> 8, width & 255))
    with path.open("xb") as out:
        out.write(
            f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {height} +X {width}\n".encode(
                "ascii"
            )
        )
        for y in range(height):
            out.write(marker)
            # RGB mantissa planes use literals; R is >=128 to normalize RGBE.
            for base, step_x, step_y in ((128, 5, 3), (64, 11, 7), (32, 7, 13)):
                for start in range(0, width, 128):
                    stop = min(start + 128, width)
                    out.write(bytes((stop - start,)))
                    out.write(
                        bytes(
                            base + ((step_x * x + step_y * y) & 127)
                            for x in range(start, stop)
                        )
                    )

            # Exponent plane uses runs, with sparse bright tiles above the background.
            for x in range(0, width, 47):
                tile = (x // 47 + 3 * (y // 19)) % 17
                exponent = 143 if tile == 0 else 122 + tile % 10
                out.write(bytes((128 + min(47, width - x), exponent)))


def write_color_mesh(path):
    """One mesh with eight packed float color sets, all validated but discarded."""
    count = 900_000
    positions = count * 12
    colors = count * 16
    size = positions + 8 * colors
    views = [{"buffer": 0, "byteOffset": 0, "byteLength": positions}]
    accessors = [
        {
            "bufferView": 0,
            "componentType": 5126,
            "count": count,
            "type": "VEC3",
            "min": [0, 0, 0],
            "max": [1, 1, 0],
        }
    ]
    attributes = {"POSITION": 0}
    for i in range(8):
        views.append(
            {"buffer": 0, "byteOffset": positions + i * colors, "byteLength": colors}
        )
        accessors.append(
            {"bufferView": i + 1, "componentType": 5126, "count": count, "type": "VEC4"}
        )
        attributes[f"COLOR_{i}"] = i + 1
    doc = {
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": size}],
        "bufferViews": views,
        "accessors": accessors,
        "meshes": [{"primitives": [{"attributes": attributes}]}],
        "nodes": [{"mesh": 0}],
        "scenes": [{"nodes": [0]}],
        "scene": 0,
    }
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    # Keep an unknown chunk after BIN to catch readers using the file tail.
    extension = struct.pack("<I", 4) + b"TESTtail"
    total = 28 + len(text) + size + len(extension)
    with path.open("xb") as out:
        out.write(b"glTF" + struct.pack("<III", 2, total, len(text)))
        out.write(b"JSON" + text + struct.pack("<I", size) + b"BIN\0")
        out.write(struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0) * (count // 3))
        for i in range(8):
            out.write(struct.pack("<4f", i / 8, 0.5, 0.75, 1) * count)
        out.write(extension)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("new_dir", type=Path)
    parser.add_argument("--side", type=int, default=512)
    parser.add_argument("--width", type=int, default=2048)
    parser.add_argument(
        "--color-mesh", action="store_true", help="also write a 126 MB GLB"
    )
    args = parser.parse_args()
    if not 2 <= args.side <= 1415:
        parser.error("--side must be between 2 and 1415 (RAYSCENE count limits)")
    if not 8 <= args.width <= 5793:
        parser.error("--width must be between 8 and 5793 (planar RLE and texel limits)")
    try:
        args.new_dir.mkdir()
    except OSError as exc:
        parser.error(f"cannot create new output directory: {exc}")
    write_grid(args.new_dir / "grid.rayscene", args.side)
    write_sky(args.new_dir / "sky.hdr", args.width)
    if args.color_mesh:
        write_color_mesh(args.new_dir / "colors.glb")


if __name__ == "__main__":
    main()
