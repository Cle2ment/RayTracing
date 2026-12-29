"""Check the full glTF -> packet -> RTX path against analytic hits."""

import argparse
import base64
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path

from test_scene_packet import compile_packet, make_fixture


def trace(exe, packet, origins, gas, instances):
    data = [str(len(origins)), *(f"{x} {y} 2 0 0 -1" for x, y in origins)]
    result = subprocess.run(
        [exe, "trace", packet],
        input="\n".join(data),
        text=True,
        check=True,
        capture_output=True,
        timeout=60,
    )
    if (
        f"GAS={gas} IAS={instances}" not in result.stderr
        or "[cleanup]" in result.stderr
    ):
        raise ValueError(result.stderr)
    hits = [json.loads(row) for row in result.stdout.splitlines()]
    if len(hits) != len(origins):
        raise ValueError("wrong ray count")
    return hits


def expect(hit, /, **values):
    for key, want in values.items():
        got = hit[key]
        if isinstance(want, list):
            if len(got) == len(want) and all(
                abs(a - b) <= 1e-5 for a, b in zip(got, want)
            ):
                continue
        elif got == want:
            continue
        raise ValueError(f"{key}: got {got}, expected {want} in {hit}")


def multi_mesh(compiler, directory):
    # Mesh 1 uses a different vertex order and plane; mesh 2 is not instanced.
    coordinates = [0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, -1, 0, 1, -1, 1, 0, -1]
    n = math.sqrt(0.5)
    raw = struct.pack("<27f", *coordinates, *([n, 0, n] * 3))
    views = [{"buffer": 0, "byteLength": 36, "byteOffset": i * 36} for i in range(3)]
    accessors = [
        {"bufferView": i, "componentType": 5126, "count": 3, "type": "VEC3"}
        for i in range(3)
    ]
    for i in range(2):
        accessors[i].update(min=[0, 0, -i], max=[1, 1, -i])
    doc = {
        "asset": {"version": "2.0"},
        "buffers": [
            {
                "byteLength": len(raw),
                "uri": "data:application/octet-stream;base64,"
                + base64.b64encode(raw).decode(),
            }
        ],
        "bufferViews": views,
        "accessors": accessors,
        "meshes": [
            {"primitives": [{"attributes": attrs}]}
            for attrs in [
                {"POSITION": 0, "NORMAL": 2},
                {"POSITION": 1},
                {"POSITION": 0},
            ]
        ],
        "nodes": [
            {"mesh": 1},
            {"mesh": 0, "translation": [2, 0, 0], "scale": [2, 1, 1]},
            {"mesh": 1, "translation": [5, 0, 0]},
        ],
        "scenes": [{"nodes": [0, 1, 2]}],
        "scene": 0,
    }
    source = directory / "multi.gltf"
    source.write_text(json.dumps(doc), encoding="utf-8")
    packet = directory / "multi.rayscene"
    compile_packet(compiler, source, packet)
    return packet


def verify(compiler, exe, directory):
    packet = make_fixture(compiler, directory)
    rays = [(0.25, 0.25), (2.25, 0.25), (4.5, 2.75), (0.5, 2.75), (-2, 0)]
    hits = trace(exe, packet, rays, 1, 2)
    for i, hit in enumerate(hits[:-1]):
        mirror = i >= 2
        expect(
            hit,
            hit=True,
            objectId=3 if mirror else 1,
            mesh=0,
            slot=i % 2,
            material=i % 2,
            primitiveIndex=i % 2,
            t=4 if mirror else 2,
            uv=[0.25, 0.25],
            barycentrics=[0.5, 0.25, 0.25],
            worldNormal=[0, 0, -1 if mirror else 1],
            shadingNormal=[0, 0, 1],
        )
    expect(hits[-1], hit=False)
    # The packed identity object is deliberately larger than the device instance ID.
    data = bytearray(packet.read_bytes())
    wide = (1 << 40) + 7
    struct.pack_into("<Q", data, 388, wide)
    struct.pack_into("<I", data, 448, 1)
    data[452:452] = struct.pack("<II", 0, 1)
    edited = directory / "override.rayscene"
    edited.write_bytes(data)
    hits = trace(exe, edited, [rays[0], rays[2]], 1, 2)
    expect(hits[0], objectId=wide, material=1)
    expect(hits[1], objectId=3, material=0)
    multi = multi_mesh(compiler, directory)
    hits = trace(exe, multi, [(0.25, 0.25), (2.5, 0.25), (5.25, 0.25)], 2, 3)
    for i in (0, 2):
        expect(
            hits[i],
            objectId=i + 1,
            mesh=1,
            t=3,
            uv=None,
            material=None,
            worldNormal=[0, 0, -1],
            shadingNormal=[0, 0, -1],
        )
    expect(
        hits[1],
        objectId=2,
        mesh=0,
        t=2,
        worldNormal=[0, 0, 1],
        shadingNormal=[1 / math.sqrt(5), 0, 2 / math.sqrt(5)],
    )
    print(
        "RTX: 10 rays passed; mirror, overrides, u64 IDs, inverse transpose, GAS=2 IAS=3"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.compiler.resolve(), args.exe.resolve(), Path(tmp))
