"""Compare two Release builds in alternating order. Inputs are 96 frames at 24 fps."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess


def invoke(exe, clip, height, tracks, prefix):
    log = prefix.with_suffix(".log")
    with log.open("xb") as stream:
        subprocess.run([exe, clip, str(height), str(tracks), prefix], stdout=stream,
                       stderr=subprocess.STDOUT, check=True, timeout=180)
    lines = log.read_text(errors="replace").splitlines()
    result = next(line for line in lines if line.startswith("result,")).split(",")
    device = next((s for s in lines if s.startswith("devices,")), "unreported")
    movie = prefix.with_suffix(".mp4")
    decoded = subprocess.check_output(["ffmpeg", "-v", "error", "-xerror", "-i", movie,
                                       "-map", "0:v:0", "-fps_mode", "passthrough",
                                       "-f", "framemd5", "-"], timeout=120)
    prefix.with_suffix(".framemd5").write_bytes(decoded)
    checksums = [line.split(b",")[-1].strip() for line in decoded.splitlines()
                 if line and not line.startswith(b"#")]
    if len(checksums) != 96 or len(set(checksums)) != 96:
        raise RuntimeError(f"Missing frames in {movie}")
    with prefix.with_suffix(".csv").open() as stream:
        samples = list(csv.DictReader(stream))
    if len(samples) != 48 or any(int(s["layers"]) != tracks for s in samples):
        raise RuntimeError(f"Missing preview layers in {prefix}")
    return dict(pixels=hashlib.sha256(b"".join(checksums)).hexdigest(),
                p95_ms=float(result[3]), fps=float(result[4]), peak_frames=int(result[5]),
                peak_bytes=int(result[6]), encoder=result[7], devices=device,
                over_frame_budget=sum(int(s["latency_ns"]) > 1e9/24 for s in samples),
                preview_during_export=sum(int(s["exported"]) < 96 for s in samples))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--rounds", type=int, default=5)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    builds = {"candidate": args.candidate.resolve()}
    if args.baseline:
        builds["baseline"] = args.baseline.resolve()
    config = dict(platform=platform.platform(), layers=os.getenv("VK_INSTANCE_LAYERS"),
                  binaries={k: [str(v), hashlib.sha256(v.read_bytes()).hexdigest()]
                            for k, v in builds.items()})
    (out / "run.json").write_text(json.dumps(config, indent=2))
    for h in [1080, 2160]:
        subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i",
                        f"testsrc2=size={h*16//9}x{h}:rate=24", "-frames:v", "96",
                        "-c:v", "libx264", "-preset", "ultrafast", "-g", "24",
                        "-pix_fmt", "yuv420p", "-n", out / f"resource-{h}.mp4"], check=True)
    results = {}
    failures = []
    i = 0
    with (out / "samples.jsonl").open("x") as stream:
        while i < args.rounds:
            i += 1
            for h in [1080, 2160]:
                for tracks in [1, 4]:
                    for name in sorted(builds, reverse=i % 2 == 0):
                        run = f"{name}-{h}-{tracks}-{i}"
                        try:
                            sample = invoke(builds[name], out / f"resource-{h}.mp4", h, tracks, out / run)
                        except (RuntimeError, subprocess.SubprocessError) as exc:
                            print(json.dumps(dict(run=run, error=str(exc))), file=stream, flush=True)
                            failures.append(run)
                            continue
                        print(json.dumps(dict(run=run, **sample)), file=stream, flush=True)
                        results.setdefault((name, h, tracks), []).append(sample)
    # All tracks use the same test pattern, so the same composition must be
    # repeatable even with four independent decoders and concurrent seeking.
    for key, rows in results.items():
        version, height, tracks = key
        reference = results.get((version, height, 1), [])
        if len({row["pixels"] for row in rows + reference}) > 1:
            failures.append(f"Inconsistent pixels for {key}")
        print(key, {metric: statistics.median(r[metric] for r in rows)
                    for metric in ("p95_ms", "fps")})

    if failures:
        raise SystemExit(f"Check logs and frame hashes for {failures}")


if __name__ == "__main__":
    main()
