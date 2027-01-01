"""Record an RTX render baseline in a new directory (EXRs and baseline.json)."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import statistics
import subprocess
import time
from pathlib import Path
from typing import Any

import numpy as np
from test_render import colors, read_exr

TIMING_KEYS = ("load_ms", "setup_ms", "gas_ms", "ias_ms", "upload_ms", "first_ms")
DEVICE = re.compile(r"^\[OptiX\] device=(.+?) SDK=(\S+)\s*$", re.MULTILINE)


def identity(path: Path) -> dict[str, str]:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            digest.update(block)
    return {"path": str(path), "sha256": digest.hexdigest()}


def telemetry(stdout: str, warm: int) -> dict[str, Any]:
    lines = [line[6:] for line in stdout.splitlines() if line.startswith("BENCH ")]
    if len(lines) != 1:
        raise ValueError(f"expected exactly one BENCH line, got {len(lines)}: {stdout}")
    data = json.loads(lines[0])
    if not isinstance(data, dict):
        raise TypeError("BENCH line is not a JSON object")
    frames = data.get("frames_ms")
    if not isinstance(frames, list) or len(frames) != 1 + warm:
        raise ValueError(f"expected {1 + warm} BENCH frame times, got {frames!r}")
    for label, value in [(key, data.get(key)) for key in TIMING_KEYS] + [
        ("frames_ms", ms) for ms in frames
    ]:
        if (
            not isinstance(value, (int, float))
            or isinstance(value, bool)
            or not math.isfinite(value)
            or value < 0
            or (label in ("first_ms", "frames_ms") and value == 0)
        ):
            raise ValueError(f"invalid BENCH {label}: {value!r}")
    for key in ("peak_bytes", "rays"):
        value = data.get(key)
        if type(value) is not int or value <= 0:
            raise ValueError(f"invalid BENCH {key}: {value!r}")
    return data


def render(
    args: argparse.Namespace, output: Path, spp: int, seed: int, warm: int | None = None
) -> tuple[dict[str, Any], np.ndarray]:
    command = [str(args.peanut), "render", str(args.scene)]
    options = {
        **{
            k: getattr(args, k)
            for k in ("environment", "width", "height", "bounces", "camera")
        },
        "output": output,
        "samples": spp,
        "seed": seed,
        "benchmark": warm,
    }
    for key, value in options.items():
        if value is not None:
            command.extend((f"--{key}", str(value)))
    start = time.perf_counter()
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    wall_ms = (time.perf_counter() - start) * 1000
    if (
        result.returncode
        or "[cleanup]" in result.stderr
        or "[cleanup]" in result.stdout
    ):
        raise ValueError(
            f"{output.name}: exit {result.returncode}\n{result.stdout}{result.stderr}"
        )
    device = DEVICE.search(result.stderr)
    if device is None:
        raise ValueError(
            f"{output.name}: missing OptiX device/SDK log\n{result.stderr}"
        )
    pixels = colors(read_exr(output, (args.width, args.height), aovs=False))
    if not np.isfinite(pixels).all() or np.any(pixels < 0):
        raise ValueError(f"{output.name}: EXR contains nonfinite or negative radiance")
    record: dict[str, Any] = {
        "command": command,
        "wall_ms": wall_ms,
        "seed": seed,
        "spp": spp,
        "hardware": {"device": device[1], "optix_sdk": device[2]},
    }
    if warm is not None:
        record["bench"] = telemetry(result.stdout, warm)
    return record, pixels


def stats(xs: list[float]) -> dict[str, int | float]:
    return {
        "n": len(xs),
        "median": statistics.median(xs),
        "min": min(xs),
        "max": max(xs),
        "p95": sorted(xs)[math.ceil(0.95 * len(xs)) - 1],
    }


def performance(runs: list[dict[str, Any]], pixel_samples: int) -> dict[str, Any]:
    groups: dict[str, list[tuple[float, int, int]]] = {
        "process_wall": [],
        "cold_to_first_result": [],
        "first_frame_fresh_process": [],
        "warm_frame": [],
    }
    for run in runs:
        bench = run["bench"]
        first, *warm = bench["frames_ms"]
        rays = bench["rays"]
        groups["process_wall"].append(
            (run["wall_ms"], (1 + len(warm)) * pixel_samples, (1 + len(warm)) * rays)
        )
        groups["cold_to_first_result"].append((bench["first_ms"], pixel_samples, rays))
        groups["first_frame_fresh_process"].append((first, pixel_samples, rays))
        groups["warm_frame"].extend((ms, pixel_samples, rays) for ms in warm)
    return {
        name: {
            "ms": stats([ms for ms, _, _ in samples]),
            "pixel_samples_per_s": stats(
                [1000 * pixels / ms for ms, pixels, _ in samples]
            ),
            "rays_per_s": stats([1000 * rays / ms for ms, _, rays in samples]),
        }
        if samples
        else {"ms": {"n": 0}}
        for name, samples in groups.items()
    }


def benchmark(args: argparse.Namespace) -> None:
    for name in ("peanut", "scene", "environment", "new_directory"):
        setattr(args, name, getattr(args, name).resolve())
    inputs = {
        name: identity(getattr(args, name))
        for name in ("peanut", "scene", "environment")
    }
    inputs["ptx"] = identity(args.peanut.with_name("Probe.ptx"))
    directory = args.new_directory
    directory.mkdir()  # Exclusive: never overwrite a baseline, even an incomplete one.
    reference, target = render(args, directory / "reference.exr", args.reference, 42)
    runs, images = [], []
    for index in range(1, args.runs + 1):
        seed = index if index < 42 else index + 1  # Never share the reference sequence.
        record, pixels = render(
            args, directory / f"seed-{seed}.exr", args.samples, seed, args.warm
        )
        if record["hardware"] != reference["hardware"]:
            raise ValueError(
                f"seed {seed}: OptiX device or SDK changed during benchmark"
            )
        runs.append(record)
        images.append(pixels)

    stack = np.asarray(images, dtype=np.float64)
    mean_delta = stack.mean(axis=0) - target
    quality = {
        "mean_image_minus_reference_rgb": mean_delta.mean(axis=(0, 1)).tolist(),
        "mean_image_rmse_vs_reference": float(np.sqrt(np.mean(mean_delta**2))),
        "across_seed_population_stddev_rms": float(np.sqrt(np.mean(stack.var(axis=0)))),
        "rmse_vs_reference_by_seed": {
            str(run["seed"]): float(np.sqrt(np.mean((image - target) ** 2)))
            for run, image in zip(runs, stack)
        },
    }
    summary = {
        "hardware": reference["hardware"],
        "performance": performance(runs, args.width * args.height * args.samples),
        "render_metrics": {
            key: stats([run["bench"][key] for run in runs])
            for key in (*TIMING_KEYS, "peak_bytes", "rays")
        },
        "quality": quality,
    }
    # Read complete EXR files only after all timed render processes have finished.
    reference["exr_sha256"] = identity(directory / "reference.exr")["sha256"]
    for run in runs:
        run["exr_sha256"] = identity(directory / f"seed-{run['seed']}.exr")["sha256"]
    report = {
        **summary,
        "inputs": inputs,
        "reference": reference,
        "runs": runs,
        "settings": {k: v for k, v in vars(args).items() if not isinstance(v, Path)},
    }
    path = directory / "baseline.json"
    with path.open("x", encoding="utf-8") as file:
        json.dump(report, file, indent=2, allow_nan=False)
        file.write("\n")
    print(json.dumps(summary, indent=2))
    print(f"Baseline: {path}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("peanut", "scene", "environment", "new_directory"):
        parser.add_argument(name, type=Path)
    for name, value in (
        ("width", 160),
        ("height", 128),
        ("samples", 16),
        ("reference", 512),
        ("bounces", 6),
        ("runs", 5),
        ("warm", 5),
        ("camera", None),
    ):
        parser.add_argument(f"--{name}", type=int, default=value)
    args = parser.parse_args()
    if min(args.width, args.height) <= 0 or args.runs < 2 or not 1 <= args.warm <= 100:
        parser.error(
            "positive width and height, at least 2 runs and 1..100 warm frames required"
        )
    if not (1 <= args.samples <= args.reference <= 65536 and 1 <= args.bounces <= 32):
        parser.error(
            "require 1 <= samples <= reference <= 65536 and 1 <= bounces <= 32"
        )
    if args.runs >= 2**32 - 1 or (
        args.camera is not None and not 1 <= args.camera < 2**64
    ):
        parser.error("runs must fit a uint32 seed; camera must be a positive uint64 ID")
    try:
        benchmark(args)
    except (OSError, ValueError, TypeError, RuntimeError, ImportError) as error:
        parser.exit(1, f"benchmark failed: {error}\n")


if __name__ == "__main__":
    main()
