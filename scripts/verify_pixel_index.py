"""Check the Lean pixel contract against the production header and optional RTX probe."""

import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VERIFY = ROOT / "verification"
MAX = (1 << 32) - 1
GRIDS = [(1, 1), (1, 7), (7, 1), (3, 2), (2, 3), (17, 11), (11, 17)]


def queries():
    # Start with complete small launches in the probe's column-major readback order.
    for w, h in GRIDS:
        for x in range(w):
            for y in range(h):
                yield w, h, w * h, x, y

    # Exercise large shapes arithmetically; never allocate a buffer of this size.
    for w, h in [(MAX, 1), (1, MAX), (65535, 65537), (65536, 65535), (7680, 4320)]:
        for x, y in [(0, 0), (w // 2, h // 2), (w - 1, h - 1)]:
            yield w, h, w * h, x, y

    yield from [
        (0, 1, 0, 0, 0),
        (1, 0, 0, 0, 0),
        (3, 2, 5, 0, 0),
        (3, 2, 7, 0, 0),
        (3, 2, 6, 3, 0),
        (3, 2, 6, 0, 2),
        (65536, 65536, 1 << 32, 0, 0),
        (65536, 65536, 0, 0, 0),
        (MAX, MAX, MAX * MAX, 0, 0),
        (MAX, MAX, 1, 0, 0),
    ]


def evaluate(command, data):
    result = subprocess.run(
        command,
        input=data,
        text=True,
        cwd=VERIFY,
        stdout=subprocess.PIPE,
        check=True,
        timeout=120,
    )
    return result.stdout.splitlines()


def compare(label, cases, actual, expected):
    if len(actual) != len(cases) or len(expected) != len(cases):
        raise ValueError(
            f"{label}: wrong result count: {len(actual)}, expected {len(cases)}"
        )
    for case, got, want in zip(cases, actual, expected):
        if got != want:
            raise ValueError(f"{label}: {case}: got {got!r}, expected {want!r}")


def check_host(cxx, cases, data, expected):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "pixel-index.exe"
        subprocess.run(
            [
                cxx,
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "pixel_index.cpp",
                "-o",
                exe,
            ],
            cwd=VERIFY,
            check=True,
            timeout=120,
        )
        rows = evaluate([exe], data)

    pairs = [row.split() for row in rows]
    if not all(len(pair) == 2 for pair in pairs):
        raise ValueError("malformed C++ output")
    compare("C++", cases, [p[0] for p in pairs], expected)
    witness = cases.index((3, 2, 6, 0, 1))
    if pairs[witness][1] == expected[witness]:
        raise ValueError("wrong-stride mutant survived the 3x2 counterexample")
    print(f"C++: {len(cases)} queries passed; wrong stride rejected at (0,1) in 3x2")


def probe_input(count):
    # A single identity instance and triangle, using the normal --probe protocol.
    return (
        f"3 1 1 {count}\n0 0 0\n1 0 0\n0 1 0\n0 1 2 0\n"
        "1 1 0 0 0 0 1 0 0 0 0 1 0\n" + "0 0 1 0 0 -1\n" * count
    )


def check_gpu(exe, cases, expected):
    start = 0
    for w, h in GRIDS:
        end = start + w * h
        result = evaluate(
            [exe, "--probe", "--indices", str(w), str(h)], probe_input(w * h)
        )
        compare("OptiX", cases[start:end], result, expected[start:end])
        start = end

    for w, h, error in [
        ("0", "2", "invalid launch width"),
        ("3", "-1", "invalid launch height"),
        ("3x", "2", "invalid launch width"),
        ("4294967296", "1", "invalid launch width"),
        ("3", "2", "Launch dimensions must match"),
        ("65536", "65536", "Launch dimensions must match"),
    ]:
        result = subprocess.run(
            [exe, "--probe", "--indices", w, h],
            input=probe_input(1),
            capture_output=True,
            text=True,
            check=False,
            timeout=60,
        )
        if result.returncode != 1 or result.stdout or error not in result.stderr:
            raise ValueError(f"unexpected response to invalid grid {w}x{h}: {result}")
    print(
        f"OptiX: {start} pixels on {len(GRIDS)} grids and invalid launch checks passed"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++", help="GCC-compatible C++17 compiler")
    parser.add_argument(
        "--gpu", type=Path, help="also test this peanut executable on RTX"
    )
    args = parser.parse_args()

    subprocess.run(["lake", "--wfail", "build"], cwd=VERIFY, check=True, timeout=300)
    cases = list(queries())
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    expected = evaluate(["lake", "env", "lean", "--run", "Main.lean"], data)
    check_host(args.cxx, cases, data, expected)
    if args.gpu:
        check_gpu(args.gpu.resolve(), cases, expected)
    else:
        print("OptiX: not requested (use --gpu PATH)")


if __name__ == "__main__":
    main()
