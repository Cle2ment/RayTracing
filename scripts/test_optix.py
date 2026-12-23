"""Verify the P1A RenderCLI probe against the generated triangle fixture."""

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
from copy import deepcopy
from pathlib import Path

FIXTURES = Path(__file__).resolve().parents[1] / "test" / "fixtures" / "p0"


def probe_input(scene):
    positions = scene["positions"]
    indices = scene["indices"]
    triangles = [(*indices[i : i + 3], 0) for i in range(0, len(indices), 3)]
    instances = [
        (instance["id"], *(value for row in instance["objectToWorld"] for value in row))
        for instance in scene["instances"]
    ]
    rays = [(*ray["origin"], *ray["direction"]) for ray in scene["rays"]]
    rows = [
        (len(positions), len(triangles), len(instances), len(rays)),
        *positions,
        *triangles,
        *instances,
        *rays,
    ]
    return "\n".join(" ".join(map(str, row)) for row in rows) + "\n"


def run_probe(exe, cwd, data, *, stress=False, env=None):
    return subprocess.run(
        [exe, "--probe", *(["--stress"] if stress else [])],
        input=data,
        cwd=cwd,
        env=env,
        check=False,  # Negative tests inspect the exit code and stderr.
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_hits(stdout, rays, expected, tolerance):
    hits = [json.loads(line) for line in stdout.splitlines()]
    require(
        len(hits) == len(rays), f"expected {len(rays)} output lines, got {len(hits)}"
    )
    for ray, hit in zip(rays, hits):
        name = ray["id"]
        want = {
            key: value
            for key, value in expected[name].items()
            if key != "worldPosition"
        }
        require(
            isinstance(hit, dict) and hit.keys() == want.keys(),
            f"{name}: wrong fields in {hit!r}",
        )
        for key, reference in want.items():
            got = hit[key]
            if key in ("hit", "instanceId", "primitiveIndex"):
                equal = type(got) is type(reference) and got == reference
            else:
                if key == "t":
                    values, targets = [got], [reference]
                else:
                    values, targets = got, reference
                equal = (
                    isinstance(values, list)
                    and len(values) == len(targets)
                    and all(
                        type(value) in (int, float)
                        and math.isclose(value, target, rel_tol=0, abs_tol=tolerance)
                        for value, target in zip(values, targets)
                    )
                )
            require(equal, f"{name}.{key}: expected {reference!r}, got {got!r}")


def check_probe(exe, cwd, scene, expected, tolerance, *, stress=False):
    result = run_probe(exe, cwd, probe_input(scene), stress=stress)
    require(
        result.returncode == 0, f"probe exited {result.returncode}: {result.stderr}"
    )
    require("[cleanup]" not in result.stderr, f"probe cleanup failed:\n{result.stderr}")
    count = len(scene["rays"])
    instances = len(scene["instances"])
    sizes = [(1, 1), (1, count), (count, 1)] * 2 if stress else [(count, 1)]
    expected_logs = [f"[OptiX] launch {w}x{h} GAS=1 IAS={instances}" for w, h in sizes]
    logs = result.stderr.splitlines()
    launch_logs = [line for line in logs if line.startswith("[OptiX] launch")]
    require(
        launch_logs == expected_logs,
        f"expected launches {expected_logs!r}; stderr:\n{result.stderr}",
    )
    check_hits(result.stdout, scene["rays"], expected, tolerance)
    for line in logs:
        if line.startswith(("[OptiX] device=", "[OptiX] launch")):
            print(line)


def changed_scene(scene, expected):
    scene, expected = deepcopy(scene), deepcopy(expected)
    identity = next(ray for ray in scene["rays"] if ray["id"] == "identity")
    instance = next(
        item
        for item in scene["instances"]
        if item["id"] == expected["identity"]["instanceId"]
    )
    new_id = max(item["id"] for item in scene["instances"]) + 1
    instance["id"] = new_id
    identity["origin"] = [0.5, 0.25, 3]
    expected["identity"].update(instanceId=new_id, t=3, barycentrics=[0.25, 0.5, 0.25])
    expected["identity"].pop("worldPosition", None)

    # Rotate +90 degrees about Y, then translate +6 on X; local (u,v,0)
    # becomes (6,v,-u), and the +Z winding normal becomes +X.
    scene["instances"].append(
        {
            "id": new_id + 1,
            "objectToWorld": [[0, 0, 1, 6], [0, 1, 0, 0], [-1, 0, 0, 0]],
        }
    )
    scene["rays"].append(
        {"id": "rotated", "origin": [8, 0.5, -0.25], "direction": [-1, 0, 0]}
    )
    expected["rotated"] = {
        "hit": True,
        "instanceId": new_id + 1,
        "primitiveIndex": 0,
        "t": 2,
        "barycentrics": [0.25, 0.25, 0.5],
        "worldNormal": [1, 0, 0],
    }

    # The second triangle's edges (1,0,1) and (0,1,1), after scaling
    # by (-2,3,1), have cross product (-3,2,-6).
    start = len(scene["positions"])
    primitive = len(scene["indices"]) // 3
    scene["positions"].extend([[2, 0, 0], [3, 0, 1], [2, 1, 1]])
    scene["indices"].extend(range(start, start + 3))
    scene["instances"].append(
        {
            "id": new_id + 2,
            "objectToWorld": [[-2, 0, 0, -5], [0, 3, 0, 0], [0, 0, 1, 0]],
        }
    )
    scene["rays"].append(
        {"id": "mirrored", "origin": [-9.5, 1.5, 2.75], "direction": [0, 0, -1]}
    )
    expected["mirrored"] = {
        "hit": True,
        "instanceId": new_id + 2,
        "primitiveIndex": primitive,
        "t": 2,
        "barycentrics": [0.25, 0.25, 0.5],
        "worldNormal": [-3 / 7, 2 / 7, -6 / 7],
    }
    return scene, expected


def check_failure(result, label, diagnostic):
    require(
        result.returncode != 0
        and not result.stdout.strip()
        and diagnostic in result.stderr,
        f"{label}: expected failure without results; got {result.returncode}, "
        f"stdout={result.stdout!r}, stderr={result.stderr!r}",
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "exe", type=Path, help="path to RenderCLI.exe (with Probe.ptx beside it)"
    )
    exe = parser.parse_args().exe.resolve()
    if not exe.is_file():
        parser.error(f"executable does not exist: {exe}")

    try:
        with tempfile.TemporaryDirectory(prefix="OptiX probe ") as tmp:
            cwd = Path(tmp)
            subprocess.run(
                [sys.executable, "-B", FIXTURES / "generate.py", cwd],
                cwd=cwd,
                check=True,
                timeout=30,
            )
            scene = json.loads((cwd / "triangle.json").read_text(encoding="utf-8"))
            reference = json.loads(
                (FIXTURES / "expected.json").read_text(encoding="utf-8")
            )["triangle"]
            expected, tolerance = reference["rays"], reference["absoluteTolerance"]
            check_probe(exe, cwd, scene, expected, tolerance, stress=True)

            copied_dir = cwd / "copied executable"
            copied_dir.mkdir()
            copied_exe = copied_dir / exe.name
            shutil.copyfile(exe, copied_exe)
            check_failure(
                run_probe(copied_exe, exe.parent, probe_input(scene)),
                "missing adjacent PTX",
                "Probe.ptx was not found next to RenderCLI.exe",
            )
            shutil.copyfile(exe.with_name("Probe.ptx"), copied_dir / "Probe.ptx")
            changed, changed_expected = changed_scene(scene, expected)
            check_probe(copied_exe, cwd, changed, changed_expected, tolerance)

            invalid = deepcopy(scene)
            invalid["indices"][0] = len(scene["positions"])
            check_failure(
                run_probe(exe, cwd, probe_input(invalid)),
                "invalid index",
                "triangle vertex index out of range",
            )
            check_failure(
                run_probe(exe, cwd, "1000001 1 1 1\n"),
                "oversized count",
                "vertex count must be in",
            )
            singular = deepcopy(scene)
            singular["instances"][0]["objectToWorld"] = [
                [1, 2, 3, 0],
                [2, 4, 6, 0],
                [0, 0, 1, 0],
            ]
            check_failure(
                run_probe(exe, cwd, probe_input(singular)),
                "singular transform",
                f"singular transform for instance ID {singular['instances'][0]['id']}",
            )
            check_failure(
                run_probe(
                    exe,
                    cwd,
                    probe_input(scene),
                    env={**os.environ, "CUDA_VISIBLE_DEVICES": "-1"},
                ),
                "no CUDA device",
                "RenderCLI: cu",
            )
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"OptiX probe test failed: {exc}\n")
    print("OptiX probe checks passed.")


if __name__ == "__main__":
    main()
