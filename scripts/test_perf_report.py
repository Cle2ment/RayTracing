"""Fixture-only tests; no GPU, native build, or third-party dependencies."""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import perf_report as perf

META = {
    "workload": "fixture",
    "protocol": "separate processes, warmed filesystem cache",
    "device": "test host GPU",
    "environment": {"driver": "example", "power": "AC"},
    "inputs": {"scene_sha256": "a" * 64},
    "build": {"compiler": "example", "mode": "release"},
    "artifacts": {"exe_sha256": "b" * 64},
}

LOAD = """stage,iteration,ms,fingerprint
scene,0,10,0123456789abcdef
scene,1,5,0123456789abcdef
scene,2,7,0123456789abcdef
environment,0,20,1234567890abcdef
environment,1,15,1234567890abcdef
environment,2,14,1234567890abcdef
"""

RGBE = """phase,backend,width,rows_per_sample,samples,median_ms,p95_ms,p99_ms,mtexels_s,fingerprint
first-call,cpp,4093,1,1,0.01,0.01,0.01,409.3,0123456789abcdef
hot,cpp,4093,64,201,0.1,0.12,0.13,2619.52,0123456789abcdef
cold-stream,cpp,4093,64,201,0.2,0.22,0.23,1309.76,0123456789abcdef
"""

DISPLAY = (
    """[OptiX] device=Example GPU SDK=90100
init_to_first_frame_ms=100
[OptiX] Denoiser ready (800x600, 75.5 MB scratch)
first_denoise_capture_interop_ms=3 first_denoise_capture_readback_ms=2
hot_mode=interop samples=32 p50_ms=0.4 p95_ms=0.7
hot_mode=readback samples=32 p50_ms=0.6 p95_ms=0.9
motion_steps=120 delivered=118 interval_p95_ms=17
settle_ms=56
"""
    + "".join(
        f"reload={i} document={i + 1} scene=primary free_bytes=100 total_bytes=200\n"
        for i in range(1, 9)
    )
    + "Studio display check passed\n"
)

ORBIT = """cold_ms=125
full_ms=10
full_ms=11
full_ms=10
full_ms=12
full_ms=11
interval_ms=17
interval_ms=19
frames=2 drag_ms=1983 tail_ms=13 settle_ms=50 exact=1
"""

WINDOW = """window_us=50 width=800 interop=1
pointer_us=100 down=1 x=480 y=200 yaw=0 pitch=0
window_us=120 width=400 interop=1
window_us=170 width=400 interop=1
pointer_us=200 down=0 x=520 y=203 yaw=5 pitch=-0.3
window_us=250 width=800 interop=1
"""


def render_capture(artifact="b", root="C:/build"):
    hardware = {"device": "GPU with spaces", "optix_sdk": "90100"}
    work = {
        "width": 2,
        "height": 3,
        "samples": 2,
        "reference": 512,
        "bounces": 4,
        "runs": 2,
        "warm": 2,
        "camera": None,
    }
    identities = {
        name: {"path": f"{root}/{name}", "sha256": digest * 64}
        for name, digest in (
            ("scene", "a"),
            ("environment", "e"),
            ("peanut", artifact),
            ("ptx", artifact),
        )
    }
    bench = {
        **dict.fromkeys(perf.TIMINGS, 1),
        "frames_ms": [5, 8, 4],
        "peak_bytes": 100,
        "rays": 50,
    }
    return {
        "inputs": identities,
        "reference": {"hardware": hardware, "seed": 42, "spp": 512, "wall_ms": 200},
        "runs": [
            {
                "hardware": hardware,
                "seed": seed,
                "spp": 2,
                "wall_ms": 100,
                "bench": dict(bench),
            }
            for seed in (1, 2)
        ],
        "settings": work,
        "hardware": hardware,
        "performance": {},
        "render_metrics": {},
        "quality": {"mean_image_minus_reference_rgb": [-0.3, 0.1, 0.0]},
    }


def render_capture_with_parity(artifact="b", root="C:/build"):
    capture = render_capture(artifact, root)
    capture["reference"]["exr_sha256"] = "a" * 64
    for run in capture["runs"]:
        run["exr_sha256"] = str(run["seed"]) * 64
        run["bench"]["rays"] += run["seed"]
    return capture


def samples(time, speed: perf.Number = 100, *, unit="ms", phase="cold"):
    return json.dumps(
        {
            "build": {
                "values": time,
                "phase": phase,
                "unit": unit,
                "direction": "lower",
            },
            "speed": {
                "values": [speed] * len(time),
                "phase": "hot",
                "unit": "MB/s",
                "direction": "higher",
            },
        }
    )


def report(kind, *raw, commit="1", metadata=None):
    return perf.report(
        kind,
        commit * 40,
        META if metadata is None else metadata,
        [
            {"path": f"sample-{index}", "raw": capture}
            for index, capture in enumerate(raw)
        ],
    )


class PerfReportTests(unittest.TestCase):
    def compare_on_cli(self, before, after, *options):
        with tempfile.TemporaryDirectory() as folder:
            paths = [Path(folder) / name for name in ("before.json", "after.json")]
            for path, saved in zip(paths, (before, after)):
                path.write_text(json.dumps(saved), encoding="utf-8")
            with (
                contextlib.redirect_stdout(io.StringIO()) as out,
                contextlib.redirect_stderr(io.StringIO()) as err,
            ):
                code = perf.main(["compare", *map(str, paths), *options])
            return code, out.getvalue(), err.getvalue()

    def test_loading_separates_first_and_repeat(self):
        result = report("loading", LOAD, LOAD.replace(",10,", ",12,"))
        metrics = result["observed"]["metrics"]
        self.assertEqual(
            metrics["scene.first_load_ms"]["values_by_capture"], [[10], [12]]
        )
        self.assertEqual(
            metrics["scene.repeat_load_ms"]["statistics"],
            {
                "n": 4,
                "median": 6,
                "p95": 7,
                "min": 5,
                "max": 7,
            },
        )
        self.assertEqual(result["captures"][0]["raw"], LOAD)

    def test_loading_rejects_mixed_and_truncated_input(self):
        for capture in (
            LOAD + LOAD,
            LOAD.replace("scene,2", "scene,1"),
            LOAD.replace("scene,1,5,0", "scene,1,5,a"),
            LOAD.replace("environment,2,14,1234567890abcdef\n", ""),
            LOAD.replace("scene,1,5", "scene,1,nan"),
        ):
            with self.subTest(capture=capture), self.assertRaises(ValueError):
                report("loading", capture)

    def test_rgbe_counts_outer_runs_not_inner_summary_samples(self):
        result = report("rgbe", RGBE, RGBE)
        metrics = result["observed"]["metrics"]
        self.assertEqual(metrics["hot.p95_ms"]["statistics"]["n"], 2)
        self.assertEqual(metrics["hot.mtexels_s"]["direction"], "higher")
        self.assertEqual(result["observed"]["identity"]["cold-stream"]["samples"], 201)
        with self.assertRaisesRegex(ValueError, "workload identity"):
            report("rgbe", RGBE, RGBE.replace("cpp", "zig"))

    def test_render_preserves_raw_and_matches_by_hash_not_path(self):
        baseline = render_capture()
        baseline["inputs"]["ptx"]["sha256"] = "d" * 64
        before = report(
            "render",
            json.dumps(baseline),
            metadata={
                **META,
                "inputs": {"scene_sha256": "A" * 64, "hdr_sha256": "E" * 64},
                "artifacts": {"exe_sha256": "B" * 64, "ptx_sha256": "D" * 64},
            },
        )
        capture = render_capture("c", "D:/build")
        capture["inputs"]["ptx"]["sha256"] = "F" * 64
        after = report(
            "render",
            json.dumps(capture),
            commit="2",
            metadata={
                **META,
                "inputs": {"scene_sha256": "a" * 64, "hdr_sha256": "e" * 64},
                "artifacts": {"exe_sha256": "c" * 64, "ptx_sha256": "f" * 64},
            },
        )
        output = perf.compare(before, after, 5)
        self.assertEqual(output["exceeded"], [])
        self.assertEqual(
            output["metrics"]["warm_frame_median.ms"]["before"],
            {
                "n": 2,
                "min": 6,
                "median": 6,
                "max": 6,
                "p95": 6,
            },
        )
        self.assertEqual(output["metrics"]["warm_frame_p95.ms"]["after"]["median"], 8)
        self.assertEqual(output["metrics"]["first_frame.ms"]["before"]["median"], 5)
        self.assertEqual(output["metrics"]["first_ms"]["before"]["median"], 1)
        self.assertNotEqual(
            before["observed"]["artifacts"], after["observed"]["artifacts"]
        )
        self.assertEqual(
            output["metrics"]["first_frame.pixel_samples_s"]["before"]["median"], 2400
        )

    def test_render_parity_accepts_matching_outputs_across_builds(self):
        before_raw = json.dumps(render_capture_with_parity())
        after_capture = render_capture_with_parity("c", "D:/build")
        after_capture["reference"]["exr_sha256"] = "A" * 64
        after_raw = json.dumps(after_capture)
        before = report("render", before_raw, before_raw)
        legacy = json.loads(before_raw)
        for record in (legacy["reference"], *legacy["runs"]):
            del record["exr_sha256"]
        legacy_raw = json.dumps(legacy)
        self.assertEqual(
            before["observed"], report("render", legacy_raw, legacy_raw)["observed"]
        )
        after = report(
            "render",
            after_raw,
            after_raw,
            commit="2",
            metadata={**META, "artifacts": {"exe_sha256": "c" * 64}},
        )
        code, stdout, stderr = self.compare_on_cli(
            before, after, "--require-render-parity", "--strict-percent", "5"
        )
        self.assertEqual((code, stderr), (0, ""))
        self.assertEqual(json.loads(stdout), perf.compare(before, after, 5))

    def test_render_parity_rejects_missing_and_invalid_exr_digests(self):
        raw = json.dumps(render_capture_with_parity())
        before = report("render", raw)
        for target, digest, message in (
            ("reference", None, "reference after: missing exr_sha256"),
            ("seed", None, "seed 2 after: missing exr_sha256"),
            ("seed", "0" * 63, "seed 2 after exr_sha256"),
            ("reference", "z" * 64, "reference after exr_sha256"),
        ):
            with self.subTest(target=target, digest=digest):
                after = report("render", raw, commit="2")
                tampered = json.loads(after["captures"][0]["raw"])
                record = (
                    tampered["reference"]
                    if target == "reference"
                    else tampered["runs"][1]
                )
                if digest is None:
                    del record["exr_sha256"]
                else:
                    record["exr_sha256"] = digest
                after["captures"][0]["raw"] = json.dumps(tampered)
                code, stdout, stderr = self.compare_on_cli(
                    before, after, "--require-render-parity"
                )
                self.assertEqual((code, stdout), (2, ""))
                self.assertIn(message, stderr)

    def test_render_parity_rejects_tampered_evidence_in_second_capture(self):
        raw = json.dumps(render_capture_with_parity())
        before = report("render", raw, raw)
        for field, message in (
            ("reference", "capture 2 reference: exr_sha256 differs"),
            ("seed", "capture 2 seed 2: exr_sha256 differs"),
            ("rays", "capture 2 seed 2: rays differ"),
        ):
            with self.subTest(field=field):
                after = report("render", raw, raw, commit="2")
                tampered = json.loads(after["captures"][1]["raw"])
                if field == "reference":
                    tampered["reference"]["exr_sha256"] = "0" * 64
                elif field == "seed":
                    tampered["runs"][1]["exr_sha256"] = "0" * 64
                else:
                    tampered["runs"][1]["bench"]["rays"] += 1
                after["captures"][1]["raw"] = json.dumps(tampered)
                code, stdout, stderr = self.compare_on_cli(
                    before, after, "--require-render-parity"
                )
                self.assertEqual((code, stdout), (2, ""))
                self.assertIn(message, stderr)

    def test_render_parity_rejects_incomplete_captures(self):
        capture = render_capture_with_parity()
        raw = json.dumps(capture)
        before = report("render", raw, raw)
        after = report("render", raw, commit="2")
        code, _, stderr = self.compare_on_cli(before, after, "--require-render-parity")
        self.assertEqual(code, 2)
        self.assertIn("capture counts differ", stderr)
        for missing, diagnostic in (("seed", "missing render runs"), ("rays", "rays")):
            with self.subTest(missing=missing):
                capture = render_capture_with_parity()
                if missing == "seed":
                    capture["runs"].pop()
                else:
                    del capture["runs"][1]["bench"]["rays"]
                after = report("render", raw, raw, commit="2")
                after["captures"][1]["raw"] = json.dumps(capture)
                code, _, stderr = self.compare_on_cli(
                    before, after, "--require-render-parity"
                )
                self.assertEqual(code, 2)
                self.assertIn(diagnostic, stderr)

    def test_render_parity_is_opt_in_and_only_accepts_render(self):
        legacy = json.dumps(render_capture())
        before = report("render", legacy)
        after = report("render", legacy, commit="2")
        code, _, stderr = self.compare_on_cli(before, after, "--strict-percent", "5")
        self.assertEqual((code, stderr), (0, ""))
        code, _, stderr = self.compare_on_cli(before, after, "--require-render-parity")
        self.assertEqual(code, 2)
        self.assertIn("rerun benchmark_render.py", stderr)

        generic_before = report("samples", samples([1]))
        generic_after = report("samples", samples([1]), commit="2")
        code, _, stderr = self.compare_on_cli(
            generic_before, generic_after, "--require-render-parity"
        )
        self.assertEqual(code, 2)
        self.assertIn("--require-render-parity requires two render reports", stderr)

    def test_render_allows_undeclared_digests(self):
        metadata = {
            **META,
            "inputs": {"fixture": "scene and HDR"},
            "artifacts": {"target": "peanut-cli"},
        }
        raw = json.dumps(render_capture())
        before = report("render", raw, metadata=metadata)
        after = report("render", raw, commit="2", metadata=metadata)
        self.assertEqual(perf.compare(before, after, 5)["exceeded"], [])

    def test_render_checks_each_declared_digest_when_collecting_and_replaying(self):
        raw = json.dumps(render_capture())
        before = report("render", raw)
        after = report("render", raw, commit="2")
        for group, field in (
            ("artifacts", "exe_sha256"),
            ("artifacts", "ptx_sha256"),
            ("inputs", "scene_sha256"),
            ("inputs", "hdr_sha256"),
        ):
            label = rf"metadata\.{group}\.{field}"
            for declaration, reason in (
                ("f" * 64, "does not match"),
                ("f" * 63, "invalid"),
                (None, "invalid"),
            ):
                metadata = {**META, group: {**META[group], field: declaration}}
                message = (
                    rf"invalid {label}"
                    if reason == "invalid"
                    else rf"{label} does not match"
                )
                with self.subTest(field=field, declaration=declaration):
                    with self.assertRaisesRegex(ValueError, message):
                        report("render", raw, metadata=metadata)
                    with self.assertRaisesRegex(ValueError, message):
                        perf.compare(before, {**after, "metadata": metadata}, 5)

    def test_render_rejects_bad_seeds_counts_nonfinite_and_mixed_builds(self):
        for field, value in (("seed", 1), ("spp", 9), ("wall_ms", float("nan"))):
            with self.subTest(field=field), self.assertRaises(ValueError):
                capture = render_capture()
                capture["runs"][1][field] = value
                report("render", json.dumps(capture))
        capture = render_capture()
        capture["runs"][1]["bench"]["frames_ms"] = [1, 2]
        with self.assertRaisesRegex(ValueError, "warm sample count"):
            report("render", json.dumps(capture))
        with self.assertRaisesRegex(ValueError, "build artifacts"):
            report(
                "render", json.dumps(render_capture()), json.dumps(render_capture("d"))
            )

    def test_motion_pause_is_distinct_from_explicit_release(self):
        key = "motion.pause_to_full_ms"
        self.assertNotIn(key, report("editor-display", DISPLAY)["observed"]["metrics"])
        row = "\npause_to_full_ms=155.5\n"
        metrics = report("editor-display", DISPLAY + row)["observed"]["metrics"]
        self.assertEqual(metrics[key]["statistics"]["median"], 155.5)
        self.assertEqual(metrics["motion.settle_ms"]["statistics"]["median"], 56)
        with self.assertRaises(ValueError):
            report("editor-display", DISPLAY + row + row)

    def test_editor_captures_are_not_mixed_with_one_another(self):
        display = report("editor-display", DISPLAY)["observed"]["metrics"]
        orbit = report("editor-orbit", ORBIT)["observed"]["metrics"]
        window = report("editor-window", WINDOW)["observed"]["metrics"]
        self.assertEqual(display["motion.delivered"]["direction"], "higher")
        self.assertEqual(display["hot.interop.p95_ms"]["statistics"]["median"], 0.7)
        self.assertEqual(orbit["interval_p95_ms"]["statistics"]["median"], 19)
        self.assertEqual(window["drag.interval_p95_us"]["statistics"]["median"], 50)
        self.assertNotIn("free_bytes", display)
        self.assertNotIn("init_to_first_frame_ms", orbit)
        for kind, raw in (
            ("editor-display", DISPLAY + DISPLAY),
            (
                "editor-display",
                DISPLAY.replace("interval_p95_ms=17", "interval_p95_ms=n/a"),
            ),
            ("editor-orbit", ORBIT.replace("exact=1", "exact=0")),
            (
                "editor-window",
                WINDOW.replace("width=400 interop=1", "width=400 interop=0", 1),
            ),
            ("editor-window", WINDOW + WINDOW),
        ):
            with self.subTest(kind=kind), self.assertRaises(ValueError):
                report(kind, raw)

    def test_window_tracks_actual_portrait_and_single_pixel_rasters(self):
        for width, height in ((321, 517), (1, 1), (1280, 720)):
            full = f"width={width} height={height} fast=0"
            fast = f"width={max(1, width // 2)} height={max(1, height // 2)} fast=1"
            raw = WINDOW.replace("width=400", fast).replace("width=800", full)
            capture = perf.editor_window(raw)
            self.assertEqual(capture.identity["full_height"], height)
            with self.assertRaises(ValueError):
                perf.editor_window(raw.replace(fast, "width=1 height=700 fast=1", 1))
            with self.assertRaises(ValueError):
                perf.editor_window(raw.replace("fast=1", "fast=0"))

    def test_window_throughput_is_normalized_by_pointer_duration(self):
        longer = WINDOW.replace(
            "pointer_us=200",
            "window_us=220 width=400 interop=1\nwindow_us=270 width=400 interop=1\npointer_us=300",
        ).replace("window_us=250", "window_us=350")
        before = report("editor-window", WINDOW)
        after = report("editor-window", longer, commit="2")
        self.assertEqual(after["captures"][0]["raw"], longer)
        output = perf.compare(before, after, 0)
        self.assertEqual(output["exceeded"], [])
        metrics = output["metrics"]
        self.assertNotIn("drag.delivered", metrics)
        fps = metrics["drag.frames_per_second"]
        self.assertEqual((fps["unit"], fps["direction"]), ("frames/s", "higher"))
        self.assertEqual(fps["before"]["median"], 20_000)
        self.assertEqual(fps["after"]["median"], 20_000)
        self.assertEqual(metrics["drag.interval_p95_us"]["after"]["median"], 50)

        slower = longer.replace("window_us=270 width=400 interop=1\n", "")
        after = report("editor-window", slower, commit="2")
        output = perf.compare(before, after, 5)
        self.assertEqual(output["exceeded"], ["drag.frames_per_second"])
        self.assertEqual(
            output["metrics"]["drag.frames_per_second"]["regression_percent"], 25
        )

    def test_legacy_window_report_requests_collect_again(self):
        saved = report("editor-window", WINDOW)
        metrics = saved["observed"]["metrics"]
        metrics.pop("drag.frames_per_second")
        metrics["drag.delivered"] = {
            "phase": "window-drag",
            "unit": "frames",
            "direction": "higher",
            "values_by_capture": [[2]],
            "statistics": perf.stats([2]),
        }
        with self.assertRaisesRegex(
            ValueError, "rerun collect from the original captures"
        ):
            perf.compare(saved, report("editor-window", WINDOW, commit="2"), 5)

    def test_editor_logs_reject_failure_after_timing_records(self):
        for kind, raw, diagnostic in (
            (
                "editor-orbit",
                ORBIT,
                "Editor test failed: Camera movement rebuilt scene resources",
            ),
            (
                "editor-display",
                DISPLAY,
                "Studio display check: Motion delivered no frames",
            ),
            ("editor-window", WINDOW, "Editor: Invalid display frame"),
            ("editor-window", WINDOW, "peanut-editor: surface creation failed"),
            (
                "editor-display",
                DISPLAY,
                "[Display] drain display: invalid resource handle",
            ),
            ("editor-window", WINDOW, "[Interop] Unsafe destruction rejected"),
            (
                "editor-window",
                WINDOW,
                "[OptiX] cuCtxSynchronize(denoiser cleanup) failed: invalid context (201)",
            ),
            ("editor-window", WINDOW, "[vulkan] Error: VkResult = -4"),
            (
                "editor-window",
                WINDOW,
                "Glfw Error 65544: WGL: Failed to create context",
            ),
        ):
            with (
                self.subTest(diagnostic=diagnostic),
                self.assertRaisesRegex(
                    ValueError, "editor capture contains failure diagnostic"
                ),
            ):
                report(kind, f"{raw}\n{diagnostic}\n")
        for kind, raw in (
            ("editor-orbit", ORBIT),
            ("editor-display", DISPLAY),
            ("editor-window", WINDOW),
        ):
            with (
                self.subTest(kind=kind),
                self.assertRaisesRegex(ValueError, "failure diagnostic"),
            ):
                report(kind, f"{raw}\n  [cleanup] cuCtxPopCurrent failed (201)\n")

    def test_editor_logs_allow_informational_and_readback_messages(self):
        readback = WINDOW.replace("interop=1", "interop=0")
        raw = (
            "[OptiX] device=Example GPU SDK=90100\n"
            "[Display] CUDA/Vulkan interop unavailable; using GPU readback: export unsupported\n"
            "[OptiX] launch 800x600 GAS=1 IAS=1\n" + readback
        )
        self.assertEqual(
            report("editor-window", raw)["observed"]["identity"]["interop"], "0"
        )

    def test_strict_threshold_uses_exact_decimal_medians_in_both_directions(self):
        old = report("samples", samples([0.3], 0.3))
        equal = report("samples", samples([0.315], 0.285), commit="2")
        over = report(
            "samples", samples([0.3150000000000001], 0.2849999999999999), commit="2"
        )
        result = perf.compare(old, equal, 5)
        self.assertEqual(result["exceeded"], [])
        self.assertEqual(result["metrics"]["build"]["regression_percent"], 5)
        self.assertEqual(result["metrics"]["speed"]["regression_percent"], 5)
        self.assertEqual(perf.compare(old, over, 5)["exceeded"], ["build", "speed"])

        old_even = report("samples", samples([0.1, 0.2]))
        equal_even = report("samples", samples([0.157, 0.158]), commit="2")
        self.assertEqual(perf.compare(old_even, equal_even, 5)["exceeded"], [])

    def test_sample_comparison_checks_direction_and_explicit_threshold(self):
        old = report("samples", samples([100, 100], 100))
        new = report("samples", samples([106, 106], 95), commit="2")
        info = perf.compare(old, new, None)
        self.assertEqual(info["exceeded"], [])
        self.assertEqual(info["metrics"]["build"]["regression_percent"], 6)
        self.assertEqual(info["metrics"]["speed"]["regression_percent"], 5)
        self.assertEqual(perf.compare(old, new, 5)["exceeded"], ["build"])
        self.assertEqual(perf.compare(new, old, 5)["exceeded"], [])

    def test_zero_baseline_and_large_exact_byte_values(self):
        large = (1 << 54) + 1
        old = report("samples", samples([0], large))
        new = report("samples", samples([1], large), commit="2")
        output = perf.compare(old, new, 5)
        self.assertEqual(output["metrics"]["speed"]["after"]["median"], large)
        self.assertIsNone(output["metrics"]["build"]["regression_percent"])
        self.assertEqual(output["exceeded"], ["build"])

    def test_comparison_rejects_incompatible_or_tampered_reports(self):
        old = report("samples", samples([1, 2]))
        for changes in (
            {"metadata": {**META, "device": "other GPU"}},
            {"metadata": {**META, "inputs": {"scene_sha256": "x" * 64}}},
            {"metadata": {**META, "build": {"mode": "debug"}}},
            {"metadata": {**META, "protocol": "different cache policy"}},
            {"version": 2},
            {"observed": {}},
        ):
            new = report("samples", samples([1, 2]), commit="2")
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                perf.compare(old, {**new, **changes}, None)
        for raw in (
            samples([1]),
            samples([1, 2], unit="s"),
            samples([1, 2], phase="hot"),
        ):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                perf.compare(old, report("samples", raw, commit="2"), None)

    def test_generic_input_validation(self):
        for raw in (
            samples([True]),
            samples([-1]),
            samples([float("nan")]),
            samples([]),
            samples([1]).replace('"unit": "ms"', '"unit": "ms", "unit": "ms"'),
        ):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                report("samples", raw)
        with self.assertRaisesRegex(ValueError, "duplicate capture"):
            perf.report(
                "samples", "1" * 40, META, [{"path": "a", "raw": samples([1])}] * 2
            )

    def test_cli_exit_codes_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            metadata = root / "metadata.json"
            metadata.write_text(json.dumps(META), encoding="utf-8")
            reports = []
            for commit, value in (
                ("1", 0.300),
                ("2", 0.315),
                ("3", 0.3150000000000001),
            ):
                capture = root / f"{commit}.capture.json"
                output = root / f"{commit}.report.json"
                capture.write_text(samples([value]), encoding="utf-8")
                args = [
                    "collect",
                    "samples",
                    "--commit",
                    commit * 40,
                    "--metadata",
                    str(metadata),
                    "-o",
                    str(output),
                    str(capture),
                ]
                self.assertEqual(perf.main(args), 0)
                original = output.read_bytes()
                with contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(perf.main(args), 2)
                self.assertEqual(output.read_bytes(), original)
                reports.append(str(output))
            args = ["compare", *reports[:2]]
            with contextlib.redirect_stdout(io.StringIO()) as stdout:
                self.assertEqual(perf.main(args), 0)
            self.assertEqual(json.loads(stdout.getvalue())["exceeded"], [])
            with contextlib.redirect_stdout(io.StringIO()) as stdout:
                self.assertEqual(perf.main([*args, "--strict-percent", "5"]), 0)
            self.assertEqual(json.loads(stdout.getvalue())["exceeded"], [])
            with contextlib.redirect_stdout(io.StringIO()) as stdout:
                self.assertEqual(
                    perf.main(
                        ["compare", reports[0], reports[2], "--strict-percent", "5"]
                    ),
                    1,
                )
            self.assertEqual(json.loads(stdout.getvalue())["exceeded"], ["build"])
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(perf.main([*args, "--strict-percent", "nan"]), 2)


if __name__ == "__main__":
    unittest.main()
