"""Regression checks for misleading success from incomplete validation inputs."""

from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from Validation.Automation import benchmark, comparison, unit
from Validation.Automation.build_paths import BuildPaths


class ValidationLayout(unittest.TestCase):
    def test_multi_config_changes_executable_paths_only(self):
        build = Path("build/example").resolve()
        single = BuildPaths(build)
        multi = BuildPaths(build, "Release")
        self.assertEqual(single.framework, build / "Validation/UnitTests/Framework")
        self.assertEqual(single.decode, build / "Validation/Benchmarks/Decode")
        self.assertEqual(single.export, build / "Validation/Benchmarks/Export")
        for name in ("framework", "decode", "export"):
            self.assertEqual(getattr(multi, name), getattr(single, name) / "Release")
        self.assertEqual(single.media, build / "Validation/Fixtures/media")
        self.assertEqual(multi.decode_fixture, single.decode_fixture)

    def test_stale_configuration_cannot_run_pre_migration_binaries(self):
        with TemporaryDirectory() as folder:
            build = Path(folder)
            registration = build / "CTestTestfile.cmake"
            registration.touch()
            cache = dict(CMAKE_PROJECT_NAME="Heisenberg", CMAKE_CTEST_COMMAND=str(registration))
            with self.assertRaisesRegex(FileNotFoundError, "Reconfigure"):
                unit.run(build, cache, "Release", build / "results", None)


class CTestResults(unittest.TestCase):
    def test_missing_binary_is_an_error_even_when_another_test_passes(self):
        xml = StringIO("""<testsuite tests="3">
            <testcase name="ok" status="run"/>
            <testcase name="optional" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/></testcase>
            <testcase name="missing" status="notrun"><skipped message="Unable to find executable"/></testcase>
        </testsuite>""")
        result = unit.summarize(xml, 8)
        self.assertEqual(result["status"], "error")
        self.assertEqual(result["counts"], dict(passed=1, skipped=1, error=1, failed=0))

    def test_empty_or_entirely_skipped_selection_cannot_pass(self):
        with self.assertRaises(ValueError):
            unit.summarize(StringIO('<testsuite tests="0"/>'), 0)
        xml = StringIO('<testsuite tests="1"><testcase name="a" status="disabled"/></testsuite>')
        self.assertEqual(unit.summarize(xml, 0)["status"], "error")


class DecodeResults(unittest.TestCase):
    def test_each_mode_requires_every_measured_round_once(self):
        row = dict(mode="default", trial=1, cpu_ms=10, peak_bytes=100,
                   sequential=dict(n=300, fps=120, steady_fps=130),
                   seek=dict(n=209, total_us=[1, 2, 3]))
        for trials in ([row], [row, row], [row, dict(row, trial=0)]):
            with self.subTest(trials=trials), self.assertRaises(ValueError):
                benchmark.summarize(trials, ["default"], 2)
        second = dict(row, trial=2, peak_bytes=200, cpu_ms=20)
        summary = benchmark.summarize([second, row], ["default"], 2)["default"]
        self.assertEqual(summary["cpu_ms"], 15)
        self.assertEqual(summary["peak_bytes"], 200)
        self.assertEqual(summary["seek_p95_us"], 2)

    def test_comparison_rejects_changed_workload_but_allows_different_binaries(self):
        env = dict.fromkeys(comparison.CONDITIONS, "same")
        before = dict(environment=dict(env, binary="old"))
        after = dict(environment=dict(env, binary="new"))
        self.assertEqual(comparison.differences(before, after), [])
        for field in ("fixture", "output_hash", "hardware", "config", "compiler_flags", "modes", "rounds"):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, field):
                changed = dict(environment={**env, field: "changed"})
                comparison.compare(("before", before), ("after", changed))
