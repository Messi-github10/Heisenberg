"""Command-line entry points for CTest, decode experiments and saved comparisons."""

import argparse
from datetime import datetime, timezone
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

from . import benchmark, comparison, report, unit
from .build_paths import ROOT, default_build


HISTORY = ROOT / "build/validation"


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    preferred = default_build()
    for name, description in [
        ("unit", "run registered CTest cases"),
        ("benchmark", "run the decode benchmark with FFmpeg verification"),
        ("compare", "compare the latest successful benchmark with its most recent compatible baseline"),
        ("all", "run all tests and decode, then compare with the latest compatible baseline"),
    ]:
        command = commands.add_parser(name, help=description, description=description)
        command.add_argument("--out", type=Path, help="new run directory (default: build/validation/<timestamp>)")
        if name != "compare":
            command.add_argument("--build", type=Path, default=preferred, help=f"CMake build directory ({preferred})")
            command.add_argument("--config", help="configuration for a multi-config build (default: Release)")
        if name == "unit":
            command.add_argument("--filter", help="CTest test name regular expression")
        if name in ("benchmark", "all"):
            command.add_argument("--rounds", type=int, default=5, help="measured rounds after one warmup (default: 5)")
            command.add_argument("--gpu", action="store_true", help="also require both D3D11VA scenarios")
        if name == "benchmark":
            command.add_argument("--module", choices=["decode"], default="decode")
        if name in ("compare", "all"):
            command.add_argument("--baseline", type=Path, help="baseline report.json or run directory")
        if name == "compare":
            command.add_argument("--candidate", type=Path, help="candidate report.json or run directory")
    args = parser.parse_args()
    if getattr(args, "rounds", 1) < 1:
        parser.error("--rounds must be positive")
    return args


def build_info(build, requested):
    cache = {}
    for line in (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
        if line and not line.startswith(("#", "//")) and "=" in line:
            key, value = line.split("=", 1)
            cache[key.split(":", 1)[0]] = value
    if cache.get("BUILD_TESTING", "").upper() not in ("ON", "TRUE", "YES", "1"):
        raise ValueError(f"Configure {build} with BUILD_TESTING=ON")
    if cache.get("CMAKE_CONFIGURATION_TYPES"):
        available = cache["CMAKE_CONFIGURATION_TYPES"].split(";")
        config = requested or "Release"
    else:
        config = requested or cache.get("CMAKE_BUILD_TYPE", "")
        available = [cache.get("CMAKE_BUILD_TYPE", "")]
    if config not in available:
        raise ValueError(f"Configuration {config} not available in {build}. Expected {available}")
    return cache, config


def compare(args, current=None):
    history = comparison.history(HISTORY)
    if current is None:
        current = comparison.load(args.candidate.resolve()) if args.candidate else next(history, None)
        if not current:
            raise ValueError("Missing candidate. Run a benchmark or pass --candidate.")
    if args.baseline:
        baseline = comparison.load(args.baseline.resolve())
    else:
        baseline = next((item for item in history if item[0] != current[0]
                         and not comparison.differences(item[1], current[1])), None)
        if not baseline:
            if args.command == "all":
                return dict(status="skipped", message="No compatible baseline found in build/validation.")
            raise ValueError("No compatible baseline. Run another benchmark or specify --baseline.")
    if baseline[0] == current[0]:
        raise ValueError("Select two different benchmark reports")
    return comparison.compare(baseline, current)


def run_stage(name, operation, *args):
    print(f"[{name}] running", flush=True)
    try:
        result = operation(*args)
    except RuntimeError as exc:
        result = dict(status="failed", message=str(exc))
    except (OSError, subprocess.SubprocessError, ET.ParseError, ValueError, KeyError, TypeError, AttributeError) as exc:
        result = dict(status="error", message=str(exc))
    message = result.get("message", "")
    if "counts" in result:
        message = ", ".join(f"{number} {key}" for key, number in result["counts"].items())
    if "modes" in result:
        message = f"{len(result['modes'])} modes, {result['requests']:,} measured requests"
    if "changes" in result:
        message = f"baseline {result['baseline']}"
    print(f"[{name}] {result['status']} {message}".rstrip(), flush=True)
    return result


def run(args, out, data):
    if args.command == "compare":
        data["compare"] = run_stage("compare", compare, args)
        return
    build = args.build.resolve()
    data["build"] = str(build)
    try:
        cache, config = build_info(build, args.config)
    except (OSError, ValueError) as exc:
        for name in ("unit", "benchmark"):
            if args.command in (name, "all"):
                data[name] = dict(status="error", message=str(exc))
        if args.command == "all":
            data["compare"] = dict(status="skipped", message="No benchmark available for comparison.")
        print(exc, file=sys.stderr)
        return
    data["config"] = config
    if args.command in ("unit", "all"):
        data["unit"] = run_stage("unit", unit.run, build, cache, config, out / "unit", getattr(args, "filter", None))
    if args.command in ("benchmark", "all"):
        data["benchmark"] = run_stage("benchmark", benchmark.run, build, cache, config, out / "decode",
                                      args.rounds, args.gpu)
    if args.command == "all":
        if data["benchmark"]["status"] == "passed":
            data["compare"] = run_stage("compare", compare, args, (out / "report.json", data["benchmark"]))
        else:
            data["compare"] = dict(status="skipped", message="Decode benchmark did not complete successfully.")


def main():
    args = arguments()
    now = datetime.now(timezone.utc)
    out = args.out.resolve() if args.out else HISTORY / f"{now:%Y%m%dT%H%M%S.%fZ}-{args.command}"
    data = dict(schema_version=1, command=args.command, started_at=now.isoformat())
    try:
        if out.exists():
            raise FileExistsError(f"Output already exists. Choose a new --out directory: {out}")
        out.mkdir(parents=True, exist_ok=False)
        print(f"Validation output: {out}", flush=True)
        run(args, out, data)
        statuses = {data[key]["status"] for key in ("unit", "benchmark", "compare") if key in data}
        data["status"] = next(status for status in ("error", "failed", "passed") if status in statuses)
        report.write(data, out)
    except OSError as exc:
        print(exc, file=sys.stderr)
        return 2
    print(f"{data['status'].upper()}  {out / 'report.md'}")
    return {"passed": 0, "failed": 1, "error": 2}[data["status"]]
