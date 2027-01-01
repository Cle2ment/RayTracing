"""Collect and compare existing performance captures; never run a benchmark.

Collect one workload on one commit. Each input is one complete capture.
For editor logs, merge stdout and stderr and verify the producer's exit status.
A log alone cannot establish that the process exited successfully.
Metadata JSON: workload, protocol, device (nonempty strings), and environment,
inputs, build, artifacts (nonempty objects). For a synthetic workload describe
its generator in inputs. Record actual toolchain/flags in build, actual host,
driver and power/cache conditions in environment or protocol, and per-build
binary identities in artifacts. The comparator matches everything except
artifacts and the commit; record input digests, not checkout-relative paths.

Samples JSON: {metric: {"phase": "cold", "unit": "ms", "direction": "lower",
                        "values": [10, 11, 9]}}. Use distinct metrics for
distinct measurement protocols. A file's values are kept in acquisition order.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import statistics
import sys
from collections.abc import Sequence
from dataclasses import dataclass, field
from decimal import Decimal, InvalidOperation
from fractions import Fraction
from pathlib import Path
from typing import Any, Union

VERSION = 1
LOAD_HEADER = "stage,iteration,ms,fingerprint"
RGBE_HEADER = (
    "phase,backend,width,rows_per_sample,samples,median_ms,p95_ms,p99_ms,"
    "mtexels_s,fingerprint"
)
TIMINGS = ("load_ms", "setup_ms", "gas_ms", "ias_ms", "upload_ms", "first_ms")
RENDER_DIGESTS = {
    "artifacts": {"exe_sha256": "peanut", "ptx_sha256": "ptx"},
    "inputs": {"scene_sha256": "scene", "hdr_sha256": "environment"},
}
CONTEXT = (
    "workload",
    "protocol",
    "device",
    "environment",
    "inputs",
    "build",
    "artifacts",
)
Number = Union[int, float]
EDITOR_FAILURE_PREFIXES = (
    "Editor test failed:",
    "Studio display check:",
    "Editor:",
    "peanut-editor:",
    "[cleanup]",
    "[Interop]",
    "[vulkan] Error: VkResult",
    "Glfw Error ",
    "Could not initalize GLFW!",
    "GLFW: Vulkan not supported!",
    "Peanut requires a Vulkan 1.3 graphics device.",
    "Error no WSI support on physical device",
)


def require(ok: bool, message: str) -> None:
    if not ok:
        raise ValueError(message)


def number(value: Any, label: str, *, minimum: Number = 0) -> Number:
    require(
        type(value) in (int, float) and math.isfinite(value) and value >= minimum,
        f"invalid {label}: {value!r}",
    )
    return value


def count(value: Any, label: str, *, minimum: int = 1) -> int:
    require(type(value) is int and value >= minimum, f"invalid {label}: {value!r}")
    return value


def text(value: Any, label: str) -> str:
    require(isinstance(value, str) and bool(value.strip()), f"invalid {label}")
    return value


def obj(value: Any, label: str) -> dict[str, Any]:
    require(
        isinstance(value, dict) and bool(value), f"{label} must be a nonempty object"
    )
    return value


def array(value: Any, label: str) -> list[Any]:
    require(
        isinstance(value, list) and bool(value), f"{label} must be a nonempty array"
    )
    return value


def encoded(value: Any) -> str:
    return json.dumps(value, sort_keys=True, allow_nan=False)


def json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    keys = [key for key, _ in pairs]
    require(len(keys) == len(set(keys)), "duplicate JSON key")
    return dict(pairs)


def decode(raw: str) -> Any:
    value = json.loads(raw, object_pairs_hook=json_object)
    encoded(value)  # Reject nonfinite numbers even in auxiliary metadata.
    return value


def rank(values: list[Number], percentile: int) -> Number:
    return sorted(values)[(percentile * len(values) + 99) // 100 - 1]


def stats(values: list[Number]) -> dict[str, Number]:
    return {
        "n": len(values),
        "min": min(values),
        "median": statistics.median(values),
        "max": max(values),
        "p95": rank(values, 95),
    }


@dataclass
class Capture:
    identity: dict[str, Any] = field(default_factory=dict)
    artifacts: dict[str, Any] = field(default_factory=dict)
    metrics: dict[str, dict[str, Any]] = field(default_factory=dict)

    def add(
        self,
        name: str,
        phase: str,
        unit: str,
        values: Sequence[Number],
        direction: str = "lower",
    ) -> None:
        require(
            bool(values) and name not in self.metrics,
            f"empty or duplicate metric {name}",
        )
        require(direction in {"lower", "higher"}, f"invalid direction for {name}")
        self.metrics[name] = {
            "phase": text(phase, "phase"),
            "unit": text(unit, "unit"),
            "direction": direction,
            "values": [number(value, name) for value in values],
        }


def csv_rows(raw: str, header: str) -> list[dict[str, str]]:
    reader = csv.DictReader(raw.splitlines(), strict=True)
    require(reader.fieldnames == header.split(","), f"expected CSV header {header}")
    rows = list(reader)
    require(bool(rows), "empty CSV capture")
    for row in rows:
        require(None not in row and all(row.values()), "missing or extra CSV field")
    return rows


def fingerprint(value: str) -> str:
    require(bool(re.fullmatch("[0-9a-f]{16}", value)), f"invalid fingerprint {value!r}")
    return value


def loading(raw: str) -> Capture:
    cap = Capture()
    rows = csv_rows(raw, LOAD_HEADER)
    for stage in ("scene", "environment"):
        batch = [row for row in rows if row["stage"] == stage]
        require(
            batch == rows[: len(batch)] and bool(batch),
            f"missing or out-of-order {stage} rows",
        )
        rows = rows[len(batch) :]
        require(
            [int(row["iteration"]) for row in batch] == list(range(len(batch))),
            f"noncontiguous {stage} iterations",
        )
        hashes = {fingerprint(row["fingerprint"]) for row in batch}
        require(len(hashes) == 1, f"{stage} fingerprint changed")
        cap.identity[stage] = {"fingerprint": hashes.pop(), "iterations": len(batch)}
        values = [float(row["ms"]) for row in batch]
        cap.add(f"{stage}.first_load_ms", "first-load", "ms", values[:1])
        if len(values) > 1:
            cap.add(f"{stage}.repeat_load_ms", "repeat-load", "ms", values[1:])
    require(not rows, "unexpected loading stage")
    require(
        cap.identity["scene"]["iterations"]
        == cap.identity["environment"]["iterations"],
        "loading stage iteration counts differ",
    )
    return cap


def rgbe(raw: str) -> Capture:
    cap = Capture()
    rows = csv_rows(raw, RGBE_HEADER)
    require(
        [row["phase"] for row in rows] == ["first-call", "hot", "cold-stream"],
        "expected first-call, hot and cold-stream RGBE rows",
    )
    for row in rows:
        phase = row["phase"]
        cap.identity[phase] = {
            "backend": text(row["backend"], "RGBE backend"),
            "width": count(int(row["width"]), "width"),
            "rows_per_sample": count(int(row["rows_per_sample"]), "rows per sample"),
            "samples": count(int(row["samples"]), "RGBE samples"),
            "fingerprint": fingerprint(row["fingerprint"]),
        }
        timings = [float(row[key]) for key in ("median_ms", "p95_ms", "p99_ms")]
        require(timings == sorted(timings), f"unordered RGBE percentiles for {phase}")
        for name, value in zip(("median_ms", "p95_ms", "p99_ms"), timings):
            cap.add(f"{phase}.{name}", phase, "ms", [value])
        cap.add(
            f"{phase}.mtexels_s", phase, "Mtexel/s", [float(row["mtexels_s"])], "higher"
        )
    first, hot, stream = cap.identity.values()
    require(
        first["samples"] == first["rows_per_sample"] == 1,
        "invalid RGBE first-call shape",
    )
    require(hot == stream, "RGBE hot and cold-stream workloads differ")
    for key in ("backend", "width", "fingerprint"):
        require(first[key] == hot[key], f"RGBE {key} changed within capture")
    return cap


def sha256(value: Any, label: str) -> str:
    digest = text(value, label)
    require(bool(re.fullmatch("[0-9a-fA-F]{64}", digest)), f"invalid {label}")
    return digest.lower()


def render(raw: str) -> Capture:
    report = obj(decode(raw), "render report")
    source = obj(report["inputs"], "render inputs")
    digests = {}
    for name in ("peanut", "ptx", "scene", "environment"):
        entry = obj(source[name], name)
        text(entry["path"], f"{name} path")
        digests[name] = sha256(entry["sha256"], f"{name} SHA256")
    settings = obj(report["settings"], "render settings")
    for key in ("width", "height", "samples", "reference", "runs", "warm", "bounces"):
        count(settings[key], key)
    if settings["camera"] is not None:
        count(settings["camera"], "camera")
    hardware = obj(report["hardware"], "render hardware")
    for key in ("device", "optix_sdk"):
        text(hardware[key], key)
    runs = array(report["runs"], "render runs")
    require(len(runs) == settings["runs"] >= 2, "missing render runs")
    seeds = [index if index < 42 else index + 1 for index in range(1, len(runs) + 1)]
    cap = Capture(
        identity={
            "inputs": {name: digests[name] for name in ("scene", "environment")},
            "settings": settings,
            "hardware": hardware,
            "seeds": seeds,
        },
        artifacts={name: digests[name] for name in ("peanut", "ptx")},
    )
    reference = obj(report["reference"], "render reference")
    require(
        reference["hardware"] == hardware
        and reference["seed"] == 42
        and reference["spp"] == settings["reference"],
        "render reference does not match settings",
    )
    number(reference["wall_ms"], "reference wall_ms")
    for run, seed in zip(runs, seeds):
        run = obj(run, "render run")
        require(
            count(run["seed"], "seed") == seed
            and run["hardware"] == hardware
            and count(run["spp"], "spp") == settings["samples"],
            "render run identity changed",
        )
        bench = obj(run["bench"], "render BENCH")
        frames = array(bench["frames_ms"], "frames_ms")
        require(len(frames) == 1 + settings["warm"], "render warm sample count changed")
        for frame in frames:
            require(number(frame, "frames_ms") > 0, "zero render frame time")
        require(
            number(run["wall_ms"], "wall_ms") > 0
            and number(bench["first_ms"], "first_ms") > 0,
            "zero render duration",
        )
        count(bench["rays"], "rays")
        count(bench["peak_bytes"], "peak_bytes")
    for key in TIMINGS + ("peak_bytes",):
        cap.add(
            key,
            "startup-to-first-frame",
            "bytes" if key == "peak_bytes" else "ms",
            [run["bench"][key] for run in runs],
        )
    pixel_samples = settings["width"] * settings["height"] * settings["samples"]
    for phase, times, frames_per_value in (
        ("process_wall", [run["wall_ms"] for run in runs], 1 + settings["warm"]),
        ("first_frame", [run["bench"]["frames_ms"][0] for run in runs], 1),
        # Use one observation per process, not N independent warm frames.
        (
            "warm_frame_median",
            [statistics.median(run["bench"]["frames_ms"][1:]) for run in runs],
            1,
        ),
        (
            "warm_frame_p95",
            [rank(run["bench"]["frames_ms"][1:], 95) for run in runs],
            1,
        ),
    ):
        cap.add(f"{phase}.ms", phase, "ms", times)
        cap.add(
            f"{phase}.pixel_samples_s",
            phase,
            "pixel-sample/s",
            [1000 * pixel_samples * frames_per_value / ms for ms in times],
            "higher",
        )
    return cap


def log_rows(raw: str, *prefixes: str) -> dict[str, list[dict[str, str]]]:
    output: dict[str, list[dict[str, str]]] = {key: [] for key in prefixes}
    for line in raw.splitlines():
        line = line.strip()
        failure = line.startswith(EDITOR_FAILURE_PREFIXES)
        if line.startswith("[Display] "):
            # Display.cpp logs cleanup errors here, but this fallback is supported.
            failure = not line.startswith(
                "[Display] CUDA/Vulkan interop unavailable; using GPU readback:"
            )
        if line.startswith("[OptiX] "):
            failure = not line.startswith(
                ("[OptiX] device=", "[OptiX] launch ", "[OptiX] Denoiser ready (")
            )
        require(not failure, f"editor capture contains failure diagnostic: {line}")
        key, _, _ = line.partition("=")
        if key in output:
            fields = [token.split("=", 1) for token in line.split()]
            require(
                all(len(pair) == 2 and all(pair) for pair in fields),
                f"invalid {key} line",
            )
            row = {pair[0]: pair[1] for pair in fields}
            require(len(row) == len(fields), f"duplicate field in {key} line")
            output[key].append(row)
    return output


def one(rows: list[dict[str, str]], key: str) -> dict[str, str]:
    require(len(rows) == 1, f"expected one {key} line")
    return rows[0]


def editor_display(raw: str) -> Capture:
    require(
        raw.splitlines().count("Studio display check passed") == 1,
        "capture must contain one successful Studio display check",
    )
    init, hot, motion, settle, pause, denoise, reloads, distinct = log_rows(
        raw,
        "init_to_first_frame_ms",
        "hot_mode",
        "motion_steps",
        "settle_ms",
        "pause_to_full_ms",
        "first_denoise_capture_interop_ms",
        "reload",
        "offline_references_differ",
    ).values()
    cap = Capture()
    key = "init_to_first_frame_ms"
    cap.add(key, "startup-to-first-present", "ms", [float(one(init, key)[key])])
    require(
        [row["hot_mode"] for row in hot] == ["interop", "readback"],
        "expected interop and readback hot display results",
    )
    for row in hot:
        mode = row["hot_mode"]
        cap.identity[f"hot.{mode}.samples"] = count(int(row["samples"]), "hot samples")
        for key in ("p50_ms", "p95_ms"):
            cap.add(f"hot.{mode}.{key}", "hot-present", "ms", [float(row[key])])
    movement = one(motion, "motion_steps")
    cap.identity["motion_steps"] = count(int(movement["motion_steps"]), "motion steps")
    delivered = count(int(movement["delivered"]), "delivered frames", minimum=2)
    require(delivered <= cap.identity["motion_steps"], "too many motion deliveries")
    cap.add("motion.delivered", "device-replay", "frames", [delivered], "higher")
    cap.add(
        "motion.interval_p95_ms",
        "device-replay",
        "ms",
        [float(movement["interval_p95_ms"])],
    )
    cap.add(
        "motion.settle_ms",
        "device-replay-settle",
        "ms",
        [float(one(settle, "settle_ms")["settle_ms"])],
    )
    if pause:  # Older captures only measured explicit release.
        key = "pause_to_full_ms"
        cap.add(
            "motion.pause_to_full_ms",
            "device-replay-pause",
            "ms",
            [float(one(pause, key)[key])],
        )
    key = "first_denoise_capture_interop_ms"
    denoise_result = one(denoise, key)
    for name in (key, "first_denoise_capture_readback_ms"):
        cap.add(name, "first-denoise-capture", "ms", [float(denoise_result[name])])
    sequence = [row["scene"] for row in reloads]
    expected = ["other", "primary"] * 4 if distinct else ["primary"] * 8
    require(
        sequence == expected
        and [int(row["reload"]) for row in reloads] == list(range(1, 9)),
        "incomplete or mixed display reloads",
    )
    if distinct:
        require(
            one(distinct, "offline_references_differ")["offline_references_differ"]
            == "1",
            "alternate display scene did not produce a distinct reference",
        )
    cap.identity["reload_scene_sequence"] = sequence
    for row in reloads:
        count(int(row["document"]), "reload document")
        free = count(int(row["free_bytes"]), "free bytes", minimum=0)
        total = count(int(row["total_bytes"]), "total bytes")
        require(free <= total, "free bytes exceed total bytes")
        # Free VRAM depends on other processes; retain raw telemetry, not a gate metric.
        require(
            cap.identity.setdefault("total_bytes", total) == total,
            "VRAM capacity changed",
        )
    return cap


def editor_orbit(raw: str) -> Capture:
    cold, full, intervals, results = log_rows(
        raw, "cold_ms", "full_ms", "interval_ms", "frames"
    ).values()
    row = one(results, "frames")
    frames = count(int(row["frames"]), "orbit frames")
    require(
        row["exact"] == "1" and frames == len(intervals) and len(full) == 5,
        "incomplete orbit capture or failed exact check",
    )
    cap = Capture()
    cap.add(
        "cold_ms", "first-orbit-frame", "ms", [float(one(cold, "cold_ms")["cold_ms"])]
    )
    cap.add("full_ms", "warm-orbit-full", "ms", [float(row["full_ms"]) for row in full])
    values = [number(float(row["interval_ms"]), "interval_ms") for row in intervals]
    cap.add("interval_p95_ms", "orbit-drag", "ms", [rank(values, 95)])
    cap.add("frames", "orbit-drag", "frames", [frames], "higher")
    cap.add("settle_ms", "orbit-settle", "ms", [float(row["settle_ms"])])
    for key in ("tail_ms", "drag_ms"):
        number(float(row[key]), key)
    return cap


def editor_window(raw: str) -> Capture:
    windows, pointers = log_rows(raw, "window_us", "pointer_us").values()
    require(
        [row["down"] for row in pointers] == ["1", "0"],
        "expected exactly one right-button drag",
    )
    start, end = [
        count(int(row["pointer_us"]), "pointer timestamp", minimum=0)
        for row in pointers
    ]
    require(start < end, "reversed pointer timestamps")
    for row in pointers:
        for key in ("x", "y", "yaw", "pitch"):
            require(math.isfinite(float(row[key])), f"invalid pointer {key}")
    times = [
        count(int(row["window_us"]), "window timestamp", minimum=0) for row in windows
    ]
    require(all(a < b for a, b in zip(times, times[1:])), "unordered window timestamps")
    require(bool(times) and times[0] < start, "missing initial full window frame")
    widths = [count(int(row["width"]), "window width") for row in windows]
    modes = {row["interop"] for row in windows}
    require(modes in ({"0"}, {"1"}), "window interop mode changed")
    full_width = widths[0]
    cap = Capture(identity={"interop": modes.pop(), "full_width": full_width})
    if any("height" in row or "fast" in row for row in windows):
        require(windows[0].get("fast") == "0", "expected initial full window frame")
        full_height = count(int(windows[0]["height"]), "window height")
        cap.identity["full_height"] = full_height
        for row, width in zip(windows, widths):
            require(row.get("fast") in {"0", "1"}, "invalid preview mode")
            divisor = 2 if row["fast"] == "1" else 1
            require(
                width == max(1, full_width // divisor)
                and int(row["height"]) == max(1, full_height // divisor),
                "window preview size changed",
            )
        fast = [row["fast"] == "1" for row in windows]
    else:
        # Legacy window logs only supported the fixed 800 x 600 preview.
        require(full_width == 800, "expected initial full window frame")
        fast = [width == 400 for width in widths]
    motion = [t for t, active in zip(times, fast) if start < t < end and active]
    require(len(motion) >= 2, "expected two or more fast updates during drag")
    cap.add("first_window_us", "startup-to-window", "us", times[:1])
    cap.add(
        "drag.frames_per_second",
        "window-drag",
        "frames/s",
        [len(motion) * 1_000_000 / (end - start)],
        "higher",
    )
    cap.add(
        "drag.interval_p95_us",
        "window-drag",
        "us",
        [rank([b - a for a, b in zip(motion, motion[1:])], 95)],
    )
    return cap


def samples(raw: str) -> Capture:
    cap = Capture()
    for name, spec in obj(decode(raw), "samples").items():
        spec = obj(spec, "sample specification")
        require(
            set(spec) == {"phase", "unit", "values", "direction"},
            f"invalid sample fields for {name}",
        )
        cap.add(
            text(name, "metric name"),
            spec["phase"],
            spec["unit"],
            array(spec["values"], "values"),
            spec["direction"],
        )
    return cap


PARSERS = {
    "loading": loading,
    "rgbe": rgbe,
    "render": render,
    "editor-display": editor_display,
    "editor-orbit": editor_orbit,
    "editor-window": editor_window,
    "samples": samples,
}


def measure(kind: str, sources: list[dict[str, str]]) -> dict[str, Any]:
    captures = []
    names = set()
    for source in array(sources, "captures"):
        path = text(source["path"], "capture path")
        require(path not in names, f"duplicate capture path: {path}")
        names.add(path)
        try:
            captures.append(PARSERS[kind](text(source["raw"], "raw capture")))
        except (ValueError, TypeError, KeyError, OverflowError, csv.Error) as error:
            raise ValueError(f"{path}: {error}") from error
    first = captures[0]
    descriptors = {
        name: {key: value for key, value in metric.items() if key != "values"}
        for name, metric in first.metrics.items()
    }
    for cap in captures:
        require(
            encoded(cap.identity) == encoded(first.identity),
            "capture workload identity changed",
        )
        require(
            cap.artifacts == first.artifacts, "build artifacts changed within report"
        )
        require(
            cap.metrics.keys() == first.metrics.keys(), "capture metric set changed"
        )
        for name, metric in cap.metrics.items():
            require(
                {key: metric[key] for key in descriptors[name]} == descriptors[name],
                f"capture metric descriptor changed: {name}",
            )
            require(
                len(metric["values"]) == len(first.metrics[name]["values"]),
                f"capture sample count changed: {name}",
            )
    metrics = {}
    for name, descriptor in descriptors.items():
        batches = [cap.metrics[name]["values"] for cap in captures]
        metrics[name] = {
            **descriptor,
            "values_by_capture": batches,
            "statistics": stats([value for batch in batches for value in batch]),
        }
    return {
        "identity": first.identity,
        "artifacts": first.artifacts,
        "metrics": metrics,
    }


def check_render_digests(metadata: dict[str, Any], observed: dict[str, Any]) -> None:
    for group, fields in RENDER_DIGESTS.items():
        measured = (
            observed["artifacts"]
            if group == "artifacts"
            else observed["identity"]["inputs"]
        )
        for key, source in fields.items():
            if key in metadata[group]:
                label = f"metadata.{group}.{key}"
                claimed = sha256(metadata[group][key], label)
                require(
                    claimed == measured[source],
                    f"{label} does not match measured {source} SHA256",
                )


def report(
    kind: str, commit: str, metadata: Any, sources: list[dict[str, str]]
) -> dict[str, Any]:
    require(kind in PARSERS, f"unknown capture format: {kind}")
    require(
        bool(re.fullmatch("[0-9a-fA-F]{40}|[0-9a-fA-F]{64}", commit)),
        "expected full git commit ID",
    )
    metadata = obj(metadata, "metadata")
    require(
        set(metadata) == set(CONTEXT), "metadata fields must be " + ", ".join(CONTEXT)
    )
    for key in CONTEXT[:3]:
        text(metadata[key], key)
    for key in CONTEXT[3:]:
        obj(metadata[key], key)
    observed = measure(kind, sources)
    if kind == "render":
        check_render_digests(metadata, observed)
    return {
        "version": VERSION,
        "kind": kind,
        "commit": commit.lower(),
        "metadata": metadata,
        "captures": sources,
        "observed": observed,
    }


def comparison_median(metric: dict[str, Any]) -> Fraction:
    # Interpret the recorded numbers as decimals and average even medians exactly.
    return statistics.median(
        Fraction(str(value)) for batch in metric["values_by_capture"] for value in batch
    )


def check_render_parity(
    before: list[dict[str, str]], after: list[dict[str, str]]
) -> None:
    require(len(before) == len(after), "render parity: capture counts differ")

    def check_exr(old: dict[str, Any], new: dict[str, Any], label: str) -> None:
        def digest(record: dict[str, Any], side: str) -> str:
            where = f"render parity: {label} {side}"
            require(
                "exr_sha256" in record,
                f"{where}: missing exr_sha256; rerun benchmark_render.py",
            )
            return sha256(record["exr_sha256"], f"{where} exr_sha256")

        require(
            digest(old, "before") == digest(new, "after"),
            f"render parity: {label}: exr_sha256 differs",
        )

    # The report replay and workload identity check already validate both seed lists.
    for index, (old, new) in enumerate(zip(before, after), start=1):
        left, right = decode(old["raw"]), decode(new["raw"])
        check_exr(left["reference"], right["reference"], f"capture {index} reference")
        for prev_run, next_run in zip(left["runs"], right["runs"]):
            label = f"capture {index} seed {prev_run['seed']}"
            check_exr(prev_run, next_run, label)
            require(
                prev_run["bench"]["rays"] == next_run["bench"]["rays"],
                f"render parity: {label}: rays differ",
            )


def compare(
    before: dict[str, Any],
    after: dict[str, Any],
    threshold: float | Decimal | None,
    *,
    require_render_parity: bool = False,
) -> dict[str, Any]:
    if require_render_parity:
        require(
            before["kind"] == after["kind"] == "render",
            "--require-render-parity requires two render reports",
        )
    for saved in (before, after):
        require(
            type(saved["version"]) is int and saved["version"] == VERSION,
            "unsupported report version",
        )
        rebuilt = report(
            saved["kind"], saved["commit"], saved["metadata"], saved["captures"]
        )
        require(
            encoded(saved) == encoded(rebuilt),
            "report observations do not match raw captures; "
            "rerun collect from the original captures"
            if saved["kind"] == "editor-window"
            else "report observations do not match raw captures",
        )
    require(
        before["commit"] != after["commit"], "comparison requires two different commits"
    )
    require(before["kind"] == after["kind"], "capture formats differ")
    for key in CONTEXT[:-1]:
        old_context, new_context = before["metadata"][key], after["metadata"][key]
        if before["kind"] == "render" and key == "inputs":
            # Replay already checked these claims. Normalize their spelling only.
            fields = RENDER_DIGESTS["inputs"]
            old_context, new_context = (
                {
                    name: value.lower() if name in fields else value
                    for name, value in group.items()
                }
                for group in (old_context, new_context)
            )
        require(
            encoded(old_context) == encoded(new_context),
            f"metadata {key} differs",
        )
    left, right = before["observed"], after["observed"]
    require(
        encoded(left["identity"]) == encoded(right["identity"]),
        "observed workload identity differs",
    )
    if require_render_parity:
        check_render_parity(before["captures"], after["captures"])
    require(left["metrics"].keys() == right["metrics"].keys(), "metric sets differ")
    results = {}
    exceeded = []
    limit = Fraction(str(threshold)) if threshold is not None else None
    for name, old in left["metrics"].items():
        new = right["metrics"][name]
        for key in ("phase", "unit", "direction"):
            require(old[key] == new[key], f"{name}: {key} differs")
        require(
            list(map(len, old["values_by_capture"]))
            == list(map(len, new["values_by_capture"])),
            f"{name}: capture/sample counts differ",
        )
        base, candidate = comparison_median(old), comparison_median(new)
        delta = candidate - base
        adverse = delta if old["direction"] == "lower" else -delta
        regression = 100 * (adverse / base) if base else (0 if not delta else None)
        if limit is not None and (
            regression > limit if regression is not None else adverse > 0
        ):
            exceeded.append(name)
        results[name] = {
            **{key: old[key] for key in ("phase", "unit", "direction")},
            "before": old["statistics"],
            "after": new["statistics"],
            "delta": delta.numerator if delta.denominator == 1 else float(delta),
            "regression_percent": float(regression) if regression is not None else None,
        }
    return {
        "version": VERSION,
        "kind": before["kind"],
        "workload": before["metadata"]["workload"],
        "before_commit": before["commit"],
        "after_commit": after["commit"],
        "strict_percent": float(threshold) if threshold is not None else None,
        "exceeded": sorted(exceeded),
        "metrics": results,
    }


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8-sig")


def main(argv: list[str] | None = None) -> int:
    cli = argparse.ArgumentParser(
        description=__doc__.split("\n", 1)[0] if __doc__ else None
    )
    commands = cli.add_subparsers(dest="command", required=True)
    collect = commands.add_parser(
        "collect",
        help="collect one workload from complete captures",
        description="For editor logs, merge stdout/stderr and verify the benchmark's exit code.",
    )
    collect.add_argument("kind", choices=PARSERS)
    collect.add_argument(
        "--commit", required=True, help="full git commit ID of the measured build"
    )
    collect.add_argument("--metadata", required=True, type=Path)
    collect.add_argument(
        "-o", "--output", required=True, type=Path, help="new report path"
    )
    collect.add_argument("inputs", nargs="+", type=Path)
    diff = commands.add_parser("compare", help="compare two compatible reports")
    diff.add_argument("before", type=Path)
    diff.add_argument("after", type=Path)
    diff.add_argument(
        "--strict-percent",
        help="exit 1 if a median regresses by more than this percentage",
    )
    diff.add_argument(
        "--require-render-parity",
        action="store_true",
        help="require identical recorded EXR SHA256 and per-seed rays for two render reports",
    )
    args = cli.parse_args(argv)
    try:
        if args.command == "collect":
            sources = [
                {"path": str(path.resolve()), "raw": read(path)} for path in args.inputs
            ]
            data = report(args.kind, args.commit, decode(read(args.metadata)), sources)
            output = json.dumps(data, indent=2, allow_nan=False) + "\n"
            with args.output.open("x", encoding="utf-8", newline="\n") as destination:
                destination.write(output)
            return 0
        threshold = None
        if args.strict_percent is not None:
            try:
                threshold = Decimal(args.strict_percent)
            except InvalidOperation as error:
                raise ValueError("invalid strict percent") from error
            require(
                threshold.is_finite()
                and threshold >= 0
                and math.isfinite(float(threshold)),
                "invalid strict percent",
            )
        data = compare(
            decode(read(args.before)),
            decode(read(args.after)),
            threshold,
            require_render_parity=args.require_render_parity,
        )
        print(json.dumps(data, indent=2, allow_nan=False))
        return 1 if data["exceeded"] else 0
    except (OSError, ValueError, TypeError, KeyError, OverflowError) as error:
        print(f"{cli.prog}: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
