"""Run from the checkout after building ExportBenchmark and optionally ExportMLT."""
import argparse
import array
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import statistics
import subprocess
import time

if __package__:
    from . import build_paths
else:
    import build_paths


def capture(*args, **kw):
    return subprocess.check_output(args, timeout=180, **kw)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture(path, w, h, n):
    # Eight frame-number bits, legal-range ramps and asymmetric stereo pulses.
    raw = path.with_suffix(".yuv")
    with raw.open("xb") as f:
        for i in range(n):
            row = bytes(210 if i & (1 << (x * 8 // w)) else 40 for x in range(w))
            f.write(row * 32)
            ramp = bytes(16 + (x + i * 3) % 220 for x in range(w))
            f.write(ramp * (h-32))
            f.write(bytes([112, 144]) * (w*h//4))
    capture("ffmpeg", "-loglevel", "error", "-f", "rawvideo", "-s", f"{w}x{h}",
            "-pix_fmt", "yuv420p", "-framerate", "30", "-i", raw,
            "-f", "lavfi", "-i",
            r"aevalsrc=if(lt(mod(n+47000\,48000)\,64)\,0.7\,0)|if(lt(mod(n+44000\,48000)\,64)\,0.7\,0):s=48000",
            "-t", str(n/30), "-c:a", "pcm_s16le", "-c:v", "libx264", "-crf", "0",
            "-colorspace", "bt709", "-color_trc", "bt709", "-color_primaries", "bt709", path)


def quality(source, path):
    # Both decoders provide YUV420P. Compare by display order from zero.
    graph = ("[0:v]setpts=PTS-STARTPTS,split[s0][s1];"
             "[1:v]setpts=PTS-STARTPTS,split[t0][t1];"
             "[s0][t0]psnr[p];[s1][t1]ssim[q]")
    log = capture("ffmpeg", "-nostats", "-i", source, "-i", path, "-filter_complex", graph,
                  "-map", "[p]", "-map", "[q]", "-f", "null", "-", stderr=subprocess.STDOUT)
    metrics = {}
    for key, token in [("psnr_db", b"average:"), ("ssim", b"All:")]:
        match = re.search(token + rb"([0-9.]+|inf)", log)
        if match:
            metrics[key] = float(match[1]) if match[1] != b"inf" else "inf"
    return metrics


def verify(path, w, h, n):
    info = json.loads(capture("ffprobe", "-v", "error", "-show_streams", "-show_packets",
                              "-show_entries", "packet=stream_index,pts,dts,duration",
                              "-of", "json", path))
    v, a = info["streams"]
    errors = []
    if (v["width"], v["height"], v["codec_name"], a["codec_name"], a["channels"],
            a["time_base"], a["sample_rate"]) != (w, h, "h264", "aac", 2, "1/48000", "48000"):
        errors.append("stream format")
    if a["duration_ts"] != n*1600:
        errors.append(f"audio duration {a['duration_ts']} != {n*1600}")
    last = {}
    for packet in info["packets"]:
        index = packet["stream_index"]
        if index in last and packet["dts"] <= last[index]:
            errors.append("non-increasing DTS")
        last[index] = packet["dts"]
    times = sorted(p["pts"] for p in info["packets"] if p["stream_index"] == v["index"])
    num, den = map(int, v["time_base"].split("/"))
    if len(times) != n or any(t*num*30 != i*den for i, t in enumerate(times)):
        errors.append("video timestamps")
    decode = ("ffmpeg", "-v", "error", "-xerror", "-i", path)
    hashes = []
    with subprocess.Popen([*decode, "-an", "-pix_fmt", "yuv420p", "-fps_mode", "passthrough",
                           "-f", "rawvideo", "-"], stdout=subprocess.PIPE) as proc:
        while frame := proc.stdout.read(w*h*3//2):
            if len(frame) != w*h*3//2:
                raise ValueError("short frame")
            marker = sum((frame[16*w+(2*b+1)*w//16] > 128) << b for b in range(8))
            if marker != len(hashes) % 256:
                errors.append(f"wrong frame {len(hashes)}")
            hashes.append(digest(frame))
        if proc.wait() or len(hashes) != n:
            errors.append("video decode")
    audio = capture(*decode, "-vn", "-f", "f32le", "-")
    pcm = array.array("f", audio)
    if len(pcm)//2 < n*1600:
        errors.append("short PCM")
    for ch, offset in enumerate([1000, 4000]):
        for pos in range(offset, n*1600, 48000):
            if max(pcm[2*pos+ch:2*(pos+64)+ch:2], default=0) < 0.3:
                errors.append(f"missing pulse {ch} at {pos}")
    return dict(**quality(path.parent/"input.mov",path), errors=errors, frames=hashes, samples=len(pcm)//2, duration=a["duration_ts"],
                audio=digest(audio[:n*1600*8]), size=path.stat().st_size,
                color=[v.get(k) for k in ("color_range", "color_space", "color_transfer", "color_primaries")])


def main():
    parser = argparse.ArgumentParser()
    build_paths.add_build_arguments(parser)
    parser.add_argument("--mlt-build", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--seconds", type=int, default=1)
    parser.add_argument("--size", default="320x180")
    args = parser.parse_args()
    w, h = map(int, args.size.split("x"))
    n = args.seconds*30
    if min(w, h) < 64 or w%2 or h%2 or args.rounds < 1 or n <= 0:
        parser.error("Use positive rounds, seconds and even dimensions >= 64")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    perf = build_paths.BuildPaths(args.build, args.config).export
    source = out / "input.mov"
    fixture(source, w, h, n)
    modes = {"A": 1, "B": 2}
    env = os.environ.copy()
    if args.mlt_build:
        mlt = args.mlt_build.resolve() / "out"
        env.update(MLT_DATA=str(mlt/"share/mlt"), MLT_REPOSITORY=str(mlt/"lib/mlt"),
                   PATH=str(mlt)+os.pathsep+env["PATH"])
        modes.update({"C": -1, "C0": 0, "C2": -2})
    report = dict(size=args.size, frames=n, cpu=platform.processor(), os=platform.platform(),
                  revision=capture("git", "rev-parse", "HEAD").decode().strip(),
                  ffmpeg=capture("ffmpeg", "-version").decode().splitlines()[0],
                  source=digest(source.read_bytes()), rounds=[], modes=modes)
    binaries = [perf/"ExportBenchmark.exe", perf/"avcodec-62.dll", perf/"avformat-62.dll"]
    if args.mlt_build:
        binaries.extend([perf/"ExportMLT.exe", mlt/"mlt-7.dll", mlt/"lib/mlt/mltavformat.dll"])
    report["binaries"] = {p.name: digest(p.read_bytes()) for p in binaries}
    report["parameters"] = dict(fps="30/1", video="libx264", audio="aac", crf=18, preset="medium",
                                gop=60, b_frames=3, encoder_threads=1, audio_rate=48000, channels=2,
                                audio_bitrate=192000, comparison="exact decoded A/B frames and PCM")
    if platform.system() == "Windows":
        gpu = capture("powershell", "-NoProfile", "-Command",
                      "Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion | ConvertTo-Json")
        report["gpu"] = json.loads(gpu.decode(errors="replace"))
    results = report["rounds"]
    for trial in range(args.rounds+1):
        for mode, param in modes.items():
            path = out / f"{mode}-{trial}.mp4"
            use_mlt = mode.startswith("C")
            cmd = [perf/("ExportMLT.exe" if use_mlt else "ExportBenchmark.exe"),
                   source, path, str(param), str(n), str(w), str(h)]
            row = dict(trial=trial, mode=mode, warmup=trial == 0)
            results.append(row)
            start = time.monotonic()
            with path.with_suffix(".log").open("wb") as log:
                run = subprocess.run(cmd, env=env, timeout=180, stdout=subprocess.PIPE, stderr=log)
            row["process_ms"] = (time.monotonic()-start)*1000
            with path.with_suffix(".log").open("ab") as log:
                log.write(run.stdout)
            if run.returncode:
                row["errors"] = [f"exit {run.returncode}"]
            else:
                line = next(x for x in run.stdout.decode(errors="replace").splitlines()
                            if x.startswith(("EXPORT ", "MLT "))).split()
                if use_mlt:
                    row.update(close_us=int(line[1]), buffer=int(line[2]), prefill=int(line[3]))
                else:
                    row.update(plan_us=int(line[1]), ready_us=int(line[2]), close_us=int(line[3]),
                               commit_and_join_us=int(line[4]), queue_budget_peak=int(line[5]),
                               readback_bytes=int(line[6]), encoder=line[7])
                row.update(verify(path, w, h, n))
                if mode == "B":
                    baseline = results[-2]
                    if any(row[key] != baseline.get(key) for key in ("frames", "audio", "color")):
                        row["errors"].append("decoded A/B mismatch")
            print(mode, trial, row.get("close_us"), row["errors"], flush=True)
            (out/"report.json").write_text(json.dumps(report, indent=2))
    report["median_close_us"] = {}
    for mode in modes:
        rows = [r for r in results if r["mode"] == mode and not r["warmup"]]
        if not any(r["errors"] for r in rows):
            report["median_close_us"][mode] = statistics.median(r["close_us"] for r in rows)
    report["mlt_comparison"] = "Not comparable: distinct color pipelines, inspect validity and color tags per run."
    (out/"report.json").write_text(json.dumps(report, indent=2))
    if any(r["errors"] for r in results if r["mode"] in ("A","B")):
        raise SystemExit("Heisenberg verification failed")


if __name__ == "__main__":
    main()
