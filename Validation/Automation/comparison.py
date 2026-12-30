"""Compare completed Validation reports, without re-running their binaries."""

import json
import math

from .run_decode_benchmark import GPU_MODES, SEEKS, SEQUENTIAL, SOFTWARE_MODES


METRICS = ("sequential_fps", "steady_fps", "seek_p95_us", "cpu_ms", "peak_bytes")
CONDITIONS = ("fixture", "config", "compiler_flags", "collector", "tracy", "platform", "hardware",
              "ffmpeg", "ffmpeg_dlls", "seed", "random", "warmup", "rounds", "modes", "output_hash")


def validate(benchmark):
    if benchmark.get("status") != "passed" or benchmark.get("module") != "decode":
        raise ValueError("Expected a successful decode benchmark")
    env = benchmark["environment"]
    for key in CONDITIONS:
        if env.get(key) in (None, "", [], {}):
            raise ValueError(f"Missing benchmark environment field {key}")
    modes = tuple(env["modes"])
    if modes not in (SOFTWARE_MODES, SOFTWARE_MODES + GPU_MODES) or set(modes) != set(benchmark["modes"]):
        raise ValueError("Incomplete decode mode coverage")
    if type(env["rounds"]) is not int or env["rounds"] < 1:
        raise ValueError("Invalid number of benchmark trials")
    if benchmark.get("requests") != (SEQUENTIAL + SEEKS) * len(modes) * env["rounds"]:
        raise ValueError("Incomplete benchmark request count")
    hardware = env["hardware"]
    if not hardware.get("cpu") or not hardware.get("logical_processors"):
        raise ValueError("Missing CPU information")
    if "gpu" in modes:
        adapters = hardware.get("graphics")
        if not adapters or any(not device.get("Name") or not device.get("DriverVersion") for device in adapters):
            raise ValueError("Missing GPU driver information")
    for mode, metrics in benchmark["modes"].items():
        for key in METRICS:
            value = metrics.get(key)
            if (type(value) not in (int, float) or not math.isfinite(value)
                    or value < 0 or (value == 0 and key != "cpu_ms")):
                raise ValueError(f"Missing or invalid measurement {mode}.{key}")


def load(path):
    if path.is_dir():
        path = path / "report.json"
    data = json.loads(path.read_text(encoding="utf-8"))
    if data.get("schema_version") != 1 or data.get("status") != "passed" or "benchmark" not in data:
        raise ValueError(f"{path} is not a completed, successful Validation benchmark report")
    validate(data["benchmark"])
    return path, data["benchmark"]


def history(directory):
    # Custom --out names need not start with a timestamp.
    paths = sorted(directory.glob("*/report.json"), key=lambda path: path.stat().st_mtime_ns, reverse=True)
    for path in paths:
        try:
            yield load(path)
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            continue


def differences(before, after):
    return [key for key in CONDITIONS if before["environment"][key] != after["environment"][key]]


def compare(baseline, candidate):
    baseline_path, before = baseline
    candidate_path, after = candidate
    mismatches = differences(before, after)
    if mismatches:
        raise ValueError("Incompatible decode reports. Different " + ", ".join(mismatches))
    changes = {}
    for mode, metrics in before["modes"].items():
        changes[mode] = {}
        for key in METRICS:
            old, new = metrics[key], after["modes"][mode][key]
            percent = round(100 * (new - old) / old, 3) if old else None
            changes[mode][key] = dict(baseline=old, candidate=new, change_pct=percent)
    return dict(status="passed", baseline=str(baseline_path), candidate=str(candidate_path),
                changes=changes)
