"""Compare Lean's RGBE byte layout with one-byte perturbations of the production decoder."""

import argparse
import subprocess
import tempfile
from pathlib import Path

from verify_pixel_index import VERIFY, compare, evaluate


def encode(rows):
    return "".join(" ".join(map(str, row)) + "\n" for row in rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument(
        "--zig-object", type=Path, help="Also test this production Rgbe.zig object"
    )
    parser.add_argument(
        "--asm-object", type=Path, help="Also test this Win64 Rgbe.asm object"
    )
    args = parser.parse_args()
    subprocess.run(
        ["lake", "--wfail", "build", "+RgbeAudit", "+RgbeMain"],
        cwd=VERIFY,
        check=True,
        timeout=300,
    )
    widths = [8, 9, 15, 16, 17, 257, 16384]
    cases = [
        (w, x, c)
        for w in widths
        for x in (range(w) if w <= 17 else (0, 1, w // 2, w - 2, w - 1))
        for c in range(4)
    ]
    invalid = [(0, 0, 0), (7, 0, 0), (16385, 0, 0), (8, 8, 0), (8, 0, 4)]
    model = evaluate(
        ["lake", "env", "lean", "--run", "RgbeMain.lean"], encode(cases + invalid)
    )
    if len(model) != len(cases) + len(invalid):
        raise ValueError("wrong Lean result count")
    compare(
        "Lean width/coordinate guards",
        invalid,
        model[len(cases) :],
        ["invalid"] * len(invalid),
    )

    sources, expected = zip(*(line.split(" ", 1) for line in model[: len(cases)]))
    queries = [(case[0], source) for case, source in zip(cases, sources)]
    # Substitute the G byte for the R byte at the first pixel: the real decoder
    # must report the G output offset instead of the R offset.
    negative = queries[1]

    backends = [("C++", [])]
    if args.zig_object is not None:
        backends.append(("Zig", ["-DPN_RGBE_ZIG", str(args.zig_object.resolve())]))
    if args.asm_object is not None:
        backends.append(("ASM", ["-DPN_RGBE_ASM", str(args.asm_object.resolve())]))
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "rgbe.exe"
        for label, flags in backends:
            subprocess.run(
                [
                    args.cxx,
                    "-std=c++20",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "rgbe.cpp",
                    "../src/rtx/EnvironmentMap.cpp",
                    *flags,
                    "-o",
                    exe,
                ],
                cwd=VERIFY,
                check=True,
                timeout=120,
            )
            actual = evaluate([exe], encode(queries + [negative]))
            if len(actual) != len(cases) + 1:
                raise ValueError(f"{label}: wrong production result count")
            compare(label, cases, actual[:-1], expected)
            if actual[-1] != expected[1] or actual[-1] == expected[0]:
                raise ValueError(
                    f"{label}: wrong-plane negative control not distinguished"
                )
            print(
                f"Lean/{label}: {len(cases)} byte perturbations passed, wrong plane rejected"
            )
    print(f"Lean: {len(invalid)} invalid width/coordinate cases rejected")


if __name__ == "__main__":
    main()
