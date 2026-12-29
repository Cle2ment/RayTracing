"""Compare the exact Lean transport model with the production C++/CUDA headers."""

import argparse
import math
import subprocess
import tempfile
from pathlib import Path
from random import Random

from verify_pixel_index import VERIFY, evaluate


def queries():
    yield (
        3,
        4,
        1,
        2,
        0,
        1,
    )  # Distinguishes power vs balance, RR compensation and Schlick.
    limit = (1 << 32) - 1
    for a, b in ((0, 1), (1, 0), (1, 1), (1, limit), (limit, 1), (limit, limit)):
        for p in (1, limit):
            for f in (0, limit):
                for m in (0, limit):
                    yield a, b, p, limit, f, m
    rng = Random(42)
    for _ in range(512):
        q = rng.randint(1, limit)
        yield (
            rng.randint(1, limit),
            rng.randint(0, limit),
            rng.randint(1, q),
            q,
            rng.randint(0, q),
            rng.randint(0, q),
        )
    yield from [
        (0, 0, 1, 1, 0, 0),
        (1, 1, 0, 1, 0, 0),
        (1, 1, 2, 1, 0, 0),
        (1, 1, 1, 1, 2, 0),
        (1, 1, 1, 1, 0, 2),
    ]


def compare(case, model, actual):
    a, b, p, q, f, m = case
    if not (a + b and 0 < p <= q and f <= q and m <= q):
        if model != "invalid" or actual != "invalid":
            raise ValueError(f"accepted invalid input {case}: {model}, {actual}")
        return
    x, y, z, w, d, s, t, total, n, pair, count = map(int, model.split())
    expected = (x / z, y / z, w / d, s / t, total / n, pair / count)
    values = tuple(map(float, actual.split()))
    if len(values) != 6:
        raise ValueError(f"invalid output: {actual}")
    # MIS and RR use doubles. Fresnel uses float arithmetic; the mean rounds once.
    tolerances = ((2e-15, 0),) * 3 + ((0, 5e-7), (6e-8, 0), (6e-8, 0))
    for index, (got, want) in enumerate(zip(values, expected)):
        rel, absolute = tolerances[index]
        if not math.isfinite(got) or not math.isclose(
            got, want, rel_tol=rel, abs_tol=absolute
        ):
            raise ValueError(f"{case} field {index}: {got} != {want}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    subprocess.run(["lake", "--wfail", "build"], cwd=VERIFY, check=True, timeout=300)
    cases = list(queries())
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    exact = evaluate(["lake", "env", "lean", "--run", "TransportMain.lean"], data)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "transport.exe"
        subprocess.run(
            [
                args.cxx,
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "transport.cpp",
                "-o",
                exe,
            ],
            cwd=VERIFY,
            check=True,
            timeout=120,
        )
        rows = evaluate([exe], data)
    if len(exact) != len(cases) or len(rows) != len(cases):
        raise ValueError("missing or extra transport results")
    for case, model, actual in zip(cases, exact, rows):
        compare(case, model, actual)

    # Counterexamples for balance weights, skipped compensation, linear Fresnel and wrong count.
    for index, wrong in ((0, 3 / 7), (2, 3), (3, 0.5), (4, 11 / 5), (5, 7 / 6)):
        mutated = rows[0].split()
        mutated[index] = str(wrong)
        try:
            compare(cases[0], exact[0], " ".join(mutated))
        except ValueError:
            continue
        raise ValueError(f"mutant survived at field {index}")
    print(f"Lean/C++: {len(cases)} transport cases passed, 5 mutants rejected")


if __name__ == "__main__":
    main()
