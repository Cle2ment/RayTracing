"""Compile the instanced scene with Rust and check the native reader without a GPU."""

import argparse
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def compile_packet(compiler, source, destination, command="compile"):
    subprocess.run([compiler, command, source, destination], check=True, timeout=60)


def make_fixture(compiler, directory):
    subprocess.run(
        [
            sys.executable,
            "-B",
            ROOT / "test/fixtures/instanced-scene/generate.py",
            directory,
        ],
        check=True,
        timeout=30,
    )
    scene = directory / "double.rayscene"
    compile_packet(compiler, directory / "double_instance.glb", scene)
    return scene


def build_reader(cxx, source, check):
    subprocess.run(
        [
            cxx,
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            ROOT / "src/rtx",
            source,
            ROOT / "src/rtx/ScenePacket.cpp",
            "-o",
            check,
        ],
        check=True,
        timeout=120,
    )


def make_editor_fixture(source, destination):
    glb = source.read_bytes()
    json_size = struct.unpack_from("<I", glb, 12)[0]
    doc = json.loads(glb[20 : 20 + json_size])
    doc["nodes"][1]["name"] = "组"
    doc["nodes"][1]["children"].append(3)
    doc["nodes"].extend([{"camera": 0, "translation": [0, 0, 4]}, {"name": "Unused"}])
    doc["cameras"] = [
        {
            "type": "orthographic",
            "orthographic": {"xmag": 1, "ymag": 1, "znear": 0, "zfar": 8},
        }
    ]
    header = json.dumps(doc, ensure_ascii=True).encode("ascii")
    header += b" " * (-len(header) % 4)
    binary = glb[20 + json_size :]
    destination.write_bytes(
        struct.pack(
            "<4sIII4s", b"glTF", 2, 20 + len(header) + len(binary), len(header), b"JSON"
        )
        + header
        + binary
    )


def node_record(node_id, parent, name=b""):
    return struct.pack("<QQI", node_id, parent, len(name)) + name


def verify_editor(compiler, cxx, directory, check, reject):
    source = directory / "editor.glb"
    make_editor_fixture(directory / "double_instance.glb", source)
    plain = directory / "editor-v1.rayscene"
    editor = directory / "editor-v2.rayscene"
    compile_packet(compiler, source, plain)
    compile_packet(compiler, source, editor, "compile-editor")

    v1 = plain.read_bytes()
    prefix = v1[:8] + struct.pack("<I", 2) + v1[12:]
    actual = editor.read_bytes()
    group_name = "组".encode()
    records = [
        node_record(1, 0, b"Identity"),
        node_record(2, 0, group_name),
        node_record(3, 2, b"MirroredScaled"),
        node_record(4, 2),
    ]

    def packet(records):
        return prefix + struct.pack("<I", len(records)) + b"".join(records)

    if actual != packet(records):
        raise RuntimeError(
            "compile-editor changed v1 render data or emitted unexpected nodes"
        )

    # Verify actual native fields, not just reader acceptance.
    probe = directory / "editor_packet.cpp"
    probe.write_text(
        r"""
#include "ScenePacket.h"
#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    const auto plain = rt::LoadScene(argv[1]);
    const auto editor = rt::LoadScene(argv[2]);
    if (!plain.nodes.empty() || editor.nodes.size() != 4 || editor.cameras.size() != 1
        || editor.nodes[0].id != 1 || editor.nodes[0].parent != 0
        || editor.nodes[0].name != "Identity"
        || editor.nodes[1].id != 2 || editor.nodes[1].parent != 0
        || editor.nodes[1].name != "\xe7\xbb\x84"
        || editor.nodes[2].id != 3 || editor.nodes[2].parent != 2
        || editor.nodes[2].name != "MirroredScaled"
        || editor.nodes[3].id != 4 || editor.nodes[3].parent != 2
        || !editor.nodes[3].name.empty() || editor.cameras[0].id != 4
        || editor.cameras[0].world != rt::Transform{1, 0, 0, 0, 0, 1, 0, 2, 0, 0, 1, 4})
    {
        std::cerr << "Native editor metadata does not match reference\n";
        return 1;
    }
}
""",
        encoding="utf-8",
    )
    editor_check = directory / "check-editor.exe"
    build_reader(cxx, probe, editor_check)
    subprocess.run([editor_check, plain, editor], check=True, timeout=30)
    subprocess.run([check, editor], check=True, timeout=30)

    # Forward parent references are legal and a deep chain must not use the stack.
    deep = directory / "deep.rayscene"
    chain = [node_record(i, i + 1) for i in range(5, 20005)] + [node_record(20005, 0)]
    deep.write_bytes(packet(records[::-1] + chain))
    subprocess.run([check, deep], check=True, timeout=30)

    reject(actual[:-1], "Truncated")
    reject(actual + b"!", "Trailing")
    reject(prefix + struct.pack("<I", 1_000_001), "Invalid scene count")
    reject(packet([node_record(0, 0), *records[1:]]), "Invalid or duplicate node ID")
    reject(packet([node_record(2, 0), *records[1:]]), "Invalid or duplicate node ID")
    reject(packet(records[1:]), "Missing object node")
    reject(packet(records[:-1]), "Missing camera node")
    reject(
        packet([records[0], node_record(2, 99), *records[2:]]), "Missing parent node"
    )
    reject(
        packet([records[0], node_record(2, 2), *records[2:]]), "Cycle in node hierarchy"
    )
    reject(
        packet([records[0], node_record(2, 3), *records[2:]]), "Cycle in node hierarchy"
    )
    for name in (
        b"\0",
        b"\x80",
        b"\xe2\x82",
        b"\xe0\x80\xaf",
        b"\xed\xa0\x80",
        b"\xf4\x90\x80\x80",
    ):
        reject(
            packet([records[0], node_record(2, 0, name), *records[2:]]),
            "Invalid node name",
        )
    reject(
        packet([records[0], node_record(2, 0, b"x" * 4097), *records[2:]]),
        "Invalid scene count",
    )
    too_many_names = records + [node_record(i, 0, b"x" * 4096) for i in range(5, 4101)]
    reject(packet(too_many_names), "Node name budget exceeded")
    print(
        "Rust/C++ editor packet: hierarchy, camera, UTF-8 and 18 corruption checks passed"
    )


def verify_mesh_blocks(directory, reject):
    # Cross the mesh reader's block boundary with an incomplete final block.
    grid = directory / "grid"
    subprocess.run(
        [
            sys.executable,
            "-B",
            ROOT / "test/fixtures/load-benchmark/generate.py",
            grid,
            "--side",
            "33",
            "--width",
            "8",
        ],
        check=True,
        timeout=30,
    )
    payload = (grid / "grid.rayscene").read_bytes()
    vertices, triangles, parts = struct.unpack_from("<3I", payload, 32)
    assert parts == 1
    indices = 44 + 12 * vertices
    normals = indices + 12 * triangles + 16
    tangents = normals + 12 * vertices
    uvs = tangents + 16 * vertices
    for offset, bits, message in [
        (44 + 12 * 1024, 0x7FC00000, "Non-finite"),
        (indices + 12 * 1024, vertices, "outside primitive"),
        (normals + 12 * 1023, 0x40000000, "Invalid direction"),
        (tangents + 16 * 768 + 12, 0, "Invalid tangent sign"),
        (tangents + 16 * 1024 + 12, 0, "Invalid tangent sign"),
        (uvs + 8 * vertices - 4, 0x7F800000, "Non-finite"),
    ]:
        bad = bytearray(payload)
        struct.pack_into("<I", bad, offset, bits)
        reject(bad, message)
    reject(payload[: uvs + 8 * vertices - 1], "Truncated")
    print("Mesh blocks: positions, indices, directions, tangent signs and UVs passed")


def verify(compiler, cxx, directory):
    scene = make_fixture(compiler, directory)
    check = directory / "check.exe"
    build_reader(cxx, ROOT / "verification/scene_packet.cpp", check)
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
        (8, 3, "Unsupported"),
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
    print("Rust/C++ scene packet: instancing and 14 corruption checks passed")
    verify_mesh_blocks(directory, reject)
    verify_editor(compiler, cxx, directory, check, reject)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify(args.compiler.resolve(), args.cxx, Path(tmp))
