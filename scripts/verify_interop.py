"""Compare all single-slot display transitions and version gates with Lean."""

import argparse
import subprocess
import tempfile
from itertools import product
from pathlib import Path

from verify_pixel_index import VERIFY, compare, evaluate


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    subprocess.run(["lake", "--wfail", "build"], cwd=VERIFY, check=True, timeout=300)
    versions = [
        (0, 0, 0, 0),
        (1, 2, 1, 2),
        (1, 2, 2, 2),
        (1, 2, 1, 3),
        (2, 3, 1, 2),
        (2**32 + 1, 2, 1, 2),
        (1, 2**32 + 2, 1, 2),
        (2**64 - 1, 2**64 - 1, 2**64 - 1, 2**64 - 1),
    ]
    # Include invalid buffer state and event codes; 8 is the rejection sentinel.
    cases = [(state, e, *v) for state, e, v in product(range(9), range(9), versions)]
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    model = evaluate(["lake", "env", "lean", "--run", "InteropMain.lean"], data)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "interop.exe"
        subprocess.run(
            [
                args.cxx,
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "interop.cpp",
                "-o",
                exe,
            ],
            cwd=VERIFY,
            check=True,
            timeout=120,
        )
        actual = evaluate([exe], data)
    compare("interop", cases, actual, model)

    # Independent negative controls: missing Vulkan fence, missing CUDA sync,
    # early destruction, cross-document publication and revision truncation.
    mutants = [
        ((1, 2, *versions[1]), "3 1"),
        ((4, 5, *versions[1]), "1 1"),
        ((3, 7, *versions[1]), "7 1"),
        ((5, 5, *versions[2]), "1 1"),
        ((5, 5, *versions[6]), "1 1"),
    ]
    for case, wrong in mutants:
        index = cases.index(case)
        try:
            compare("mutant", [case], [wrong], [model[index]])
        except ValueError:
            continue
        raise ValueError(f"mutant survived: {case}")
    print(
        f"Lean/C++: {len(cases)} display cases passed, {len(mutants)} mutants rejected"
    )


if __name__ == "__main__":
    main()
