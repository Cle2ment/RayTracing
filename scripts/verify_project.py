"""Check project identity validation and the on-disk record against Lean."""

import argparse
import subprocess
import tempfile
from pathlib import Path
from random import Random

from verify_pixel_index import VERIFY, compare, evaluate

MAX64 = (1 << 64) - 1


def decimal(values):
    return " ".join(map(str, values))


def acceptance_cases(rng):
    originals = [(300, 300, 0), (12, 12, 300), (47, 47, 42)]
    copies = [(9, 12, 300), (MAX64, 47, 42), (8, 300, 0)]
    saved = originals + copies
    cases = []

    def add(label, accepted, candidate=saved, imported=originals, version=1, matches=1):
        fields = [version, matches, len(imported), len(candidate)]
        fields.extend(word for entry in imported + candidate for word in entry)
        cases.append((label, f"a {decimal(fields)}", str(accepted)))

    add("originals only", 1, originals)
    add("source order with appended copies", 1)
    add("copies need not be sorted", 1, originals + copies[::-1])
    add(
        "64-bit source and parent",
        1,
        [(MAX64, MAX64, 1 << 63), (1, MAX64, 1 << 63)],
        [(MAX64, MAX64, 1 << 63)],
    )
    add("old version", 0, version=0)
    add("future version", 0, version=2)
    add("version low byte only", 0, version=257)
    add("changed resource", 0, matches=0)
    add("empty project", 0, [], [])
    add("copies without source scene", 0, copies, [])
    add("missing original", 0, originals[:2])
    add("reordered originals", 0, originals[::-1] + copies)
    add("inserted copy before originals", 0, copies + originals)
    add("edited original ID", 0, [(301, 300, 0)] + saved[1:])
    add("edited original source", 0, [(300, 301, 0)] + saved[1:])
    add("edited original parent", 0, [(300, 300, 301)] + saved[1:])
    add("copy has zero ID", 0, originals + [(0, 12, 300)])
    add("copy reuses original ID", 0, originals + [(47, 12, 300)])
    add("copy reuses copy ID", 0, saved + [(9, 47, 42)])
    add("copy source absent", 0, originals + [(9, 1234, 300)])
    add("source must not be a copy", 0, saved + [(10, 9, 300)])
    add("copy has changed parent", 0, originals + [(9, 12, 0)])
    # Parent inheritance alone permits this collision with an external group ID.
    add("copy is its own parent", 0, originals + [(42, 47, 42)])
    add("original is its own parent", 0, [(3, 3, 3)], [(3, 3, 3)])
    add("source repeats an ID", 0, originals + originals, originals + originals)
    add("source ID is zero", 0, [(0, 0, 1)], [(0, 0, 1)])
    add("source is not original", 0, [(3, 4, 0)], [(3, 4, 0)])
    add("64-bit IDs must not alias", 1, [(2, 2, 0), (2 + (1 << 32), 2, 0)], [(2, 2, 0)])
    add(
        "64-bit parent must not truncate",
        0,
        [(2, 2, 3 + (1 << 32)), (4, 2, 3)],
        [(2, 2, 3 + (1 << 32))],
    )

    for count in range(1, 25):
        ids = rng.sample(range(1 << 32, 1 << 33), 2 * count)
        base = [(id_, id_, 1 + i) for i, id_ in enumerate(ids[:count])]
        duplicates = [
            (copy, source, parent)
            for copy, (_, source, parent) in zip(ids[count:], base)
        ]
        add(f"generated {count} originals and copies", 1, base + duplicates, base)
        add(
            f"generated {count} changed parent",
            0,
            base + duplicates[:-1] + [(ids[-1], base[-1][0], 0)],
            base,
        )
    return cases


def codec_cases(rng):
    triples = [
        (0, 0, 0),
        (MAX64, MAX64, MAX64),
        (0x0102030405060708, 0x1122334455667788, 0x90ABCDEF10203040),
        (255, 256, 257),
    ]
    triples.extend((1 << bit, 1 << (63 - bit), MAX64 ^ (1 << bit)) for bit in range(64))
    triples.extend(tuple(rng.getrandbits(64) for _ in range(3)) for _ in range(64))
    cases = []
    for i, triple in enumerate(triples):
        bytes_ = b"".join(x.to_bytes(8, "little") for x in triple)
        cases.append((f"encode {i}", f"e {decimal(triple)}", decimal(bytes_)))
    # Feed bytes separately so two matching endianness/field-order bugs cannot cancel.
    for i, bytes_ in enumerate(
        [bytes(range(24)), bytes(range(255, 231, -1))]
        + [bytes(rng.getrandbits(8) for _ in range(24)) for _ in range(130)]
    ):
        decoded = (
            int.from_bytes(bytes_[offset : offset + 8], "little")
            for offset in (0, 8, 16)
        )
        cases.append((f"decode {i}", f"d {decimal(bytes_)}", decimal(decoded)))
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    subprocess.run(
        ["lake", "--wfail", "build", "ProjectAudit", "ProjectMain"],
        cwd=VERIFY,
        check=True,
        timeout=300,
    )
    rng = Random(6)
    acceptance = acceptance_cases(rng)
    codec = codec_cases(rng)
    names, queries, expected = zip(*(acceptance + codec))
    data = "\n".join(queries) + "\n"
    model = evaluate(["lake", "env", "lean", "--run", "ProjectMain.lean"], data)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "project.exe"
        subprocess.run(
            [
                args.cxx,
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "project.cpp",
                "-o",
                exe,
            ],
            cwd=VERIFY,
            check=True,
            timeout=120,
        )
        actual = evaluate([exe], data)
    compare("independent controls vs Lean", names, model, expected)
    compare("production C++ vs Lean", names, actual, model)
    accepted = sum(expected == "1" for _, _, expected in acceptance)
    print(
        f"Lean/C++: {accepted} acceptance controls, {len(acceptance) - accepted} rejection "
        f"controls and {len(codec)} little-endian encode/decode cases passed"
    )


if __name__ == "__main__":
    main()
