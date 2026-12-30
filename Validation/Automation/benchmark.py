"""Aggregate the existing decode experiment without timing Python or child processes."""

import json
import math
import os
from statistics import median
import subprocess

from . import run_decode_benchmark as decode
from .build_paths import BuildPaths
from .comparison import validate


def hardware(gpu):
    import winreg

    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
        cpu = winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
    info = dict(cpu=cpu, logical_processors=os.cpu_count())
    if gpu:
        query = """
        $ErrorActionPreference = 'Stop'
        [Console]::OutputEncoding = [Text.Encoding]::UTF8
        $devices = Get-CimInstance Win32_VideoController | Sort-Object Name |
            Select-Object Name,DriverVersion
        ConvertTo-Json -InputObject @($devices) -Compress
        """
        output = subprocess.check_output(["powershell.exe", "-NoProfile", "-NonInteractive",
                                          "-Command", query], timeout=30)
        adapters = json.loads(output)
        if not adapters or any(not entry.get("DriverVersion") for entry in adapters):
            raise OSError("Cannot identify the graphics drivers for --gpu")
        info["graphics"] = adapters
    return info


def summarize(rows, modes, rounds):
    samples = {mode: {} for mode in modes}
    for row in rows:
        mode, trial = row["mode"], row["trial"]
        if mode not in samples or not 1 <= trial <= rounds or trial in samples[mode]:
            raise ValueError(f"Unexpected or duplicate decode trial {mode}/{trial}")
        sequential, seek = row["sequential"], row["seek"]
        if (sequential["n"], seek["n"]) != (decode.SEQUENTIAL, decode.SEEKS):
            raise ValueError(f"Incomplete decode trial {mode}/{trial}")
        samples[mode][trial] = dict(sequential_fps=sequential["fps"], steady_fps=sequential["steady_fps"],
                                    seek_p95_us=seek["total_us"][1], cpu_ms=row["cpu_ms"],
                                    peak_bytes=row["peak_bytes"])
    results = {}
    for mode, trials in samples.items():
        if len(trials) != rounds:
            raise ValueError(f"Expected {rounds} trials for {mode}, got {len(trials)}")
        results[mode] = {}
        for name in trials[1]:
            values = [trial[name] for trial in trials.values()]
            if any(not math.isfinite(v) or v < 0 for v in values):
                raise ValueError(f"Invalid {mode} measurement for {name}")
            results[mode][name] = max(values) if name == "peak_bytes" else median(values)
    return results


def run(build, cache, config, out, rounds, gpu):
    if not config:
        raise ValueError("Set CMAKE_BUILD_TYPE for a comparable decode benchmark")
    if cache.get("HEISENBERG_IMAGE_OPERATORS_ONLY") == "ON":
        raise ValueError("DecodeBenchmark needs a full framework build with HEISENBERG_IMAGE_OPERATORS_ONLY=OFF.")
    subdir = config if cache.get("CMAKE_CONFIGURATION_TYPES") else None
    binary = BuildPaths(build, subdir).decode / "DecodeBenchmark.exe"
    if not binary.is_file():
        raise FileNotFoundError(f"Missing {binary}. Build the DecodeBenchmark target in {build}.")
    machine = hardware(gpu)
    environment, rows = decode.run(build=build, config=subdir, out=out, rounds=rounds, gpu=gpu)
    environment.update(hardware=machine, config=config, collector="Utiles/Performance",
                       tracy=cache.get("HEISENBERG_ENABLE_PERFORMANCE", "OFF"),
                       compiler_flags=[cache.get("CMAKE_CXX_FLAGS", ""),
                                       cache.get("CMAKE_CXX_FLAGS_" + config.upper(), "")])
    (out / "environment.json").write_text(json.dumps(environment, indent=2), encoding="utf-8")
    modes = decode.SOFTWARE_MODES + (decode.GPU_MODES if gpu else ())
    requests = sum(row["sequential"]["n"] + row["seek"]["n"] for row in rows)
    result = dict(status="passed", module="decode", environment=environment, requests=requests,
                  modes=summarize(rows, modes, rounds))
    validate(result)
    return result
