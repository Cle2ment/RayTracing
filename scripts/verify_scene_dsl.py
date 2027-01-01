"""Compare the Haskell sphere and light grids through Rust and C++ with Lean."""

import argparse
import json
import struct
import subprocess
import tempfile
from pathlib import Path

from verify_pixel_index import VERIFY, compare, evaluate

MODEL = ["lake", "env", "lean", "--run", "SceneDslMain.lean"]
INVALID_SIDES = ("0", "129", "-1", "2.5", "two", " 2 ", "2\t", "18446744073709551617")


def duplicate_first_center(source: Path, dest: Path, first_cell: int) -> None:
    # Edit only the GLB JSON chunk; retain the untouched binary geometry.
    data = source.read_bytes()
    if data[:8] != b"glTF\x02\x00\x00\x00" or data[16:20] != b"JSON":
        raise ValueError("negative control requires a GLB v2 JSON chunk")
    size = struct.unpack_from("<I", data, 12)[0]
    document = json.loads(data[20 : 20 + size])
    first, second = document["nodes"][first_cell : first_cell + 2]
    if first["translation"] == second["translation"]:
        raise ValueError("negative control must change the first translation")
    first["translation"] = second["translation"]
    chunk = json.dumps(document, separators=(",", ":")).encode("ascii")
    chunk += b" " * (-len(chunk) % 4)
    tail = data[20 + size :]
    header = struct.pack("<II", 20 + len(chunk) + len(tail), len(chunk))
    dest.write_bytes(data[:8] + header + b"JSON" + chunk + tail)


def observe(assets: Path, driver: Path, glb: Path) -> list[str]:
    packet = glb.with_suffix(".rayscene")
    subprocess.run([assets, "compile", glb, packet], check=True, timeout=120)
    return evaluate([driver, packet], "")


def check_rejections(generator: Path, work: Path, preset: str, prefix: str) -> None:
    compare(
        "Lean invalid sides",
        INVALID_SIDES,
        evaluate(MODEL, "\n".join(prefix + side for side in INVALID_SIDES) + "\n"),
        ["invalid"] * len(INVALID_SIDES),
    )
    for index, side in enumerate(INVALID_SIDES):
        glb = work / f"{preset}-invalid-{index}.glb"
        result = subprocess.run(
            [generator, preset, glb, side],
            check=False,
            capture_output=True,
            text=True,
            timeout=120,
        )
        if result.returncode != 1 or "SIDE" not in result.stderr or glb.exists():
            raise ValueError(
                f"{preset}: Haskell did not reject SIDE={side!r} cleanly: "
                f"exit {result.returncode}, stderr {result.stderr!r}"
            )


def check_cases(
    generator: Path,
    assets: Path,
    driver: Path,
    work: Path,
    preset: str,
    prefix: str,
    first_cell: int,
) -> None:
    for side in (1, 2, 3, 8, 17, 127, 128, None):
        name = f"SIDE={side}" if side is not None else "default SIDE"
        name = f"{preset} {name}"
        glb = work / f"{preset}-{side}.glb"
        side_arg = [] if side is None else [str(side)]
        subprocess.run([generator, preset, glb, *side_arg], check=True, timeout=120)
        expected = evaluate(MODEL, f"{prefix}{10 if side is None else side}\n")
        actual = observe(assets, driver, glb)
        rows = ["scene counts", *(f"object row {i}" for i in range(len(expected) - 1))]
        compare(name, rows, actual, expected)
        print(f"{name}: {len(actual) - 1} objects match Lean", flush=True)

        if side == 2:
            changed = work / f"{preset}-duplicated-center.glb"
            duplicate_first_center(glb, changed, first_cell)
            mutated = observe(assets, driver, changed)
            # Keep IDs, mesh/material references and all other rows unchanged.
            row = 1 + first_cell
            isolated = actual.copy()
            isolated[row] = " ".join(
                actual[row].split()[:3] + actual[row + 1].split()[3:]
            )
            compare(f"{name} negative-control isolation", rows, mutated, isolated)
            try:
                compare("duplicate center", rows, mutated, expected)
            except ValueError:
                print("Negative control: valid GLB with a duplicate center disagrees")
            else:
                raise ValueError("Duplicate center unexpectedly matched Lean")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generator", type=Path, help="path to peanut-scene-dsl")
    parser.add_argument("assets", type=Path, help="path to peanut-assets")
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    generator = args.generator.resolve(strict=True)
    assets = args.assets.resolve(strict=True)
    subprocess.run(
        ["lake", "--wfail", "build", "SceneDslAudit", "SceneDslMain"],
        cwd=VERIFY,
        check=True,
        timeout=300,
    )
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        driver = work / "scene-dsl.exe"
        subprocess.run(
            [
                args.cxx,
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "scene_dsl.cpp",
                "../src/rtx/ScenePacket.cpp",
                "-o",
                driver,
            ],
            cwd=VERIFY,
            check=True,
            timeout=120,
        )
        for preset, prefix, first_cell in (
            ("sphere-grid", "", 0),
            ("light-grid", "lights ", 1),
        ):
            check_cases(generator, assets, driver, work, preset, prefix, first_cell)
            check_rejections(generator, work, preset, prefix)
            print(
                f"{preset}: Haskell and Lean rejected {len(INVALID_SIDES)} invalid sides"
            )


if __name__ == "__main__":
    main()
