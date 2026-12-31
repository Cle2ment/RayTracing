#!/usr/bin/env python3
"""Generate the instanced scene fixtures without dependencies or downloads."""

import argparse
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path


def encode_json(value, **kwargs):
    return json.dumps(value, **kwargs).encode("ascii")


def triangle():
    data = {
        "positions": [[0, 0, 0], [1, 0, 0], [0, 1, 0]],
        "indices": [0, 1, 2],
        "instances": [
            {"id": 7, "objectToWorld": [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0]]},
            {"id": 21, "objectToWorld": [[2, 0, 0, 3], [0, 1, 0, 1], [0, 0, 1, -2]]},
        ],
        "rays": [
            {"id": "identity", "origin": [0.25, 0.5, 2], "direction": [0, 0, -1]},
            {"id": "transformed", "origin": [3.5, 1.25, 2], "direction": [0, 0, -1]},
            {"id": "miss", "origin": [0.75, 0.75, 2], "direction": [0, 0, -1]},
        ],
    }
    return encode_json(data, indent=2) + b"\n"


def png(rows):
    def chunk(kind, data):
        crc = zlib.crc32(kind + data)
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

    # RGB8, filter 0 per row. Use a single stored DEFLATE block so that output
    # bytes don't depend on the compression heuristics of an installed zlib.
    raw = b"".join(b"\0" + bytes(row) for row in rows)
    stream = (
        b"\x78\x01\x01"
        + struct.pack("<HH", len(raw), 0xFFFF - len(raw))
        + raw
        + struct.pack(">I", zlib.adler32(raw))
    )
    ihdr = struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", stream)
        + chunk(b"IEND", b"")
    )


def double_instance_glb():
    binary = bytearray()
    views, accessors = [], []

    def add_view(data, target=None):
        binary.extend(b"\0" * (-len(binary) % 4))
        view = {"buffer": 0, "byteOffset": len(binary), "byteLength": len(data)}
        if target is not None:
            view["target"] = target
        views.append(view)
        binary.extend(data)
        return len(views) - 1

    def add_accessor(fmt, values, component_type, kind, count, target, **bounds):
        view = add_view(struct.pack("<" + fmt, *values), target)
        accessors.append(
            {
                "bufferView": view,
                "componentType": component_type,
                "count": count,
                "type": kind,
                **bounds,
            }
        )
        return len(accessors) - 1

    def attribute(values, kind, **bounds):
        return add_accessor(f"{len(values)}f", values, 5126, kind, 3, 34962, **bounds)

    # UV v increases along +Y; at v=0 glTF addresses the PNG's top row.
    shared = {
        "NORMAL": attribute([0, 0, 1] * 3, "VEC3"),
        "TANGENT": attribute([1, 0, 0, 1] * 3, "VEC4"),
        "TEXCOORD_0": attribute([0, 0, 1, 0, 0, 1], "VEC2"),
    }
    primitives = []
    for material, x in enumerate((0, 2)):
        position = attribute(
            [x, 0, 0, x + 1, 0, 0, x, 1, 0],
            "VEC3",
            min=[x, 0, 0],
            max=[x + 1, 1, 0],
        )
        primitives.append(
            {"attributes": {"POSITION": position, **shared}, "material": material}
        )
    primitives[0]["indices"] = add_accessor("3H", [0, 1, 2], 5123, "SCALAR", 3, 34963)

    color = png(([128, 128, 128, 255, 0, 0], [0, 255, 0, 0, 0, 255]))
    normal = png(([128, 128, 255, 204, 128, 230], [128, 204, 230, 51, 128, 230]))
    images = [
        {"name": name, "bufferView": add_view(data), "mimeType": "image/png"}
        for name, data in (("BaseColor", color), ("TangentNormal", normal))
    ]
    doc = {
        "asset": {"version": "2.0", "generator": "Peanut Studio two-instance fixture"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1]}],
        "nodes": [
            {"name": "Identity", "mesh": 0},
            {"name": "OffsetParent", "translation": [0, 2, 0], "children": [2]},
            {
                "name": "MirroredScaled",
                "mesh": 0,
                "translation": [5, 0, -2],
                "scale": [-2, 3, 1],
            },
        ],
        "meshes": [{"name": "TwoMaterials", "primitives": primitives}],
        "materials": [
            {
                "name": "Textured",
                "pbrMetallicRoughness": {
                    "baseColorTexture": {"index": 0},
                    "metallicFactor": 0,
                    "roughnessFactor": 1,
                },
                "normalTexture": {"index": 1},
            },
            {
                "name": "Solid",
                "pbrMetallicRoughness": {
                    "baseColorFactor": [0.25, 0.5, 0.75, 1],
                    "metallicFactor": 0,
                    "roughnessFactor": 1,
                },
            },
        ],
        "textures": [{"sampler": 0, "source": source} for source in (0, 1)],
        "samplers": [
            {"magFilter": 9728, "minFilter": 9728, "wrapS": 33071, "wrapT": 33071}
        ],
        "images": images,
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": views,
        "accessors": accessors,
    }
    header = encode_json(doc, separators=(",", ":"))
    header += b" " * (-len(header) % 4)
    binary.extend(b"\0" * (-len(binary) % 4))
    return b"".join(
        (
            struct.pack("<4sII", b"glTF", 2, 28 + len(header) + len(binary)),
            struct.pack("<I4s", len(header), b"JSON"),
            header,
            struct.pack("<I4s", len(binary), b"BIN\0"),
            binary,
        )
    )


def hdri():
    # Radiance RGBE, top-to-bottom, left-to-right. Encode width 8 using
    # channel-wise literal packets in the modern scanline format.
    image = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n")
    for y in range(4):
        pixels = [(128, 128, 128, 127)] * 8  # (0.25, 0.25, 0.25)
        if y == 1:
            pixels[2] = (128, 64, 32, 132)  # (8, 4, 2)
        image.extend((2, 2, 0, 8))
        for channel in zip(*pixels):
            image.extend((8, *channel))
    return bytes(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="directory for generated assets")
    parser.add_argument(
        "--check", action="store_true", help="verify existing assets without writing"
    )
    args = parser.parse_args()

    assets = {
        "triangle.json": triangle(),
        "double_instance.glb": double_instance_glb(),
        "environment.hdr": hdri(),
    }
    expected = json.loads(
        Path(__file__).with_name("expected.json").read_text(encoding="utf-8")
    )
    if assets.keys() != expected["files"].keys():
        parser.exit(1, "generated asset list does not match expected.json\n")

    for name, data in assets.items():
        sha = hashlib.sha256(data).hexdigest()
        if {"bytes": len(data), "sha256": sha} != expected["files"][name]:
            parser.exit(
                1,
                f"{name}: generator output differs from expected.json ({len(data)} bytes, {sha})\n",
            )

    if not args.check:
        args.output.mkdir(parents=True, exist_ok=True)
    ok = True
    for name, data in assets.items():
        target = args.output / name
        if args.check:
            try:
                if target.read_bytes() != data:
                    raise ValueError("contents differ from expected bytes")
            except (OSError, ValueError) as exc:
                print(f"{target}: {exc}", file=sys.stderr)
                ok = False
                continue
        else:
            target.write_bytes(data)
        print(f"{expected['files'][name]['sha256']}  {target}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
