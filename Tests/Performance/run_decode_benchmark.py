"""Reproduce the 30 fps timeline / 24 fps source experiment on Windows."""
import argparse
import csv
from collections import defaultdict
import ctypes as ct
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def version(path):
    def git(*args):
        return subprocess.check_output(["git", "-C", path, *args])
    changes = git("diff", "--binary", "HEAD")
    for name in git("ls-files", "--others", "--exclude-standard", "-z").split(b"\0"):
        if name:
            changes += name + b"\0" + (path / os.fsdecode(name)).read_bytes()
    return dict(head=git("rev-parse", "HEAD").decode().strip(),
                changes=hashlib.sha256(changes).hexdigest() if changes else None)


def fnv(data):
    value = 14695981039346656037
    for b in data:
        value = ((value ^ b) * 1099511628211) & 0xffffffffffffffff
    return value


def oracle(exe, media):
    def decode(args, count, size):
        raw = subprocess.check_output([exe, "-v", "error", "-threads", "1", "-i", media, *args, "-"])
        if len(raw) < count * size:
            raise RuntimeError("fixture shorter than the expected timeline")
        return [fnv(raw[i * size:(i + 1) * size]) for i in range(count)]
    frames = decode(["-an", "-fps_mode", "passthrough", "-pix_fmt", "yuv420p", "-f", "rawvideo"],
                    240, 160 * 90 * 3 // 2)
    audio = decode(["-vn", "-ac", "1", "-ar", "44100", "-f", "f32le"], 300, 1470 * 4)
    return frames, audio


def execute(command, path, env):
    with path.open("wb") as output, path.with_suffix(".log").open("wb") as log:
        with subprocess.Popen(command, stdout=output, stderr=log, env=env) as proc:
            if proc.wait():
                raise RuntimeError(f"decode failed, see {path} and {log.name}")
            if os.name != "nt":
                return {}
            # The Windows process handle remains valid after exit until closed.
            handle = ct.c_void_p(int(proc._handle))
            times = [ct.c_uint64() for _ in range(4)]
            if not ct.windll.kernel32.GetProcessTimes(handle, *map(ct.byref, times)):
                raise ct.WinError()
            class Counters(ct.Structure):
                _fields_ = [("cb", ct.c_uint32), ("faults", ct.c_uint32),
                            ("peak", ct.c_size_t), ("remaining", ct.c_size_t * 7)]
            mem = Counters()
            mem.cb = ct.sizeof(mem)
            if not ct.windll.psapi.GetProcessMemoryInfo(handle, ct.byref(mem), mem.cb):
                raise ct.WinError()
            return dict(cpu_ms=(times[2].value + times[3].value) / 10000, peak_bytes=mem.peak)


def report(rows, frames, audio, mode):
    def quantiles(values):
        values = sorted(values)
        return [values[math.ceil(len(values) * p / 100) - 1] for p in (50, 95, 99)]
    videos = [int(r["video_us"]) for r in rows]
    sounds = [int(r["audio_us"]) for r in rows]
    combined = [v + a for v, a in zip(videos, sounds)]
    exact = later = pcm = 0
    for r in rows:
        i = int(r["target"])
        target = i * 24 // 30
        image = int(r["image_hash"])
        if image == frames[target]:
            exact += 1
        elif target + 1 < len(frames) and image == frames[target + 1]:
            later += 1
        pcm += int(r["audio_hash"]) == audio[i]
        if int(r["valid"]) != 1:
            raise ValueError(f"{mode} failed at {i}")
    if mode not in ("mlt", "mlt-cache") and (exact != len(rows) or mode == "native" and pcm != len(rows)):
        raise ValueError(f"{mode} differs from FFmpeg, matched {exact} pictures and {pcm} native audio blocks")
    return dict(n=len(rows), video_us=quantiles(videos), audio_us=quantiles(sounds),
                total_us=quantiles(combined), fps=round(len(rows) * 1e6 / sum(combined), 2),
                first_us=combined[0], pictures=exact, one_later=later,
                pcm=pcm if mode in ("native", "mlt", "mlt-cache") else None,
                counts={k: int(rows[-1][k]) for k in ("opens", "reopens", "seeks", "flushes",
                        "video_frames", "skip_packets", "prefetched", "retries", "video_hits", "audio_reused",
                        "audio_replays", "audio_seeks", "peak_packet_bytes", "fallbacks", "read_packets",
                        "packet_stalls", "packet_wait_ns") if k in rows[-1]})


def batches(rows, frames):
    groups = defaultdict(list)
    for row in rows:
        i = int(row["actual"])
        if i < 0 or i >= len(frames) or int(row["image_hash"]) != frames[i]:
            raise ValueError(f"invalid layer at {row}")
        groups[f"{row['mode']}-{row['layers']}"].append(row)
    if len(groups) != 13:
        raise ValueError("incomplete batches")
    results = {}
    for key, layers in groups.items():
        requests = [row for row in layers if row["layer"] == "0"]
        scrub = key.startswith("scrub")
        if len(requests) != (11 if scrub else 209) or len(layers) != len(requests) * int(layers[0]["layers"]):
            raise ValueError(f"incomplete {key}")
        values = sorted(int(r["video_us"]) for r in requests)
        results[key] = dict(n=len(values), video_us=[values[math.ceil(len(values) * q / 100) - 1]
                             for q in (50, 95, 99)], opens=int(requests[-1]["opens"]),
                             seeks=int(requests[-1]["seeks"]))
        for metric in ("queue_ns", "source_ns", "dispatch_ns", "assembly_ns"):
            measurements = sorted(int(r[metric]) for r in requests)
            results[key][metric] = [measurements[math.ceil(len(values) * q / 100) - 1] for q in (50, 95, 99)]
        if scrub:
            results[key].update(approximate=sum(int(r["approximate"]) for r in requests),
                                error_s=max(float(r["error_s"]) for r in requests),
                                release_us=int(requests[-1]["video_us"]))
    return results


def overlap(rows, frames, timeline):
    reports = {}
    for size in (1, 2, 4, 8):
        group = [r for r in rows if int(r["layers"]) == size]
        if len(group) != size * len(timeline):
            raise ValueError(f"incomplete MLT {size}-cut group")
        exact = later = 0
        times = []
        for n, row in enumerate(group):
            request, layer = divmod(n, size)
            target = int(timeline[request]["target"]) % 90
            if (int(row["request"]), int(row["layer"]), int(row["target"])) != (request, layer, target):
                raise ValueError(f"unexpected MLT cut request {row}")
            if not layer:
                times.append(int(row["video_us"]))
            expected = (target + 30 * layer) * 24 // 30
            digest = int(row["image_hash"])
            if digest == frames[expected]:
                exact += 1
            elif expected + 1 < len(frames) and digest == frames[expected + 1]:
                later += 1
        times.sort()
        reports[str(size)] = dict(n=len(group), pictures=exact, one_later=later,
                                  unmatched=len(group) - exact - later,
                                  clone_ids=[int(r["clone"]) for r in group[:size]],
                                  video_us=[times[math.ceil(len(times) * q / 100) - 1] for q in (50, 95, 99)])
    return reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "cmake-build-release")
    parser.add_argument("--mlt-build", type=Path)
    parser.add_argument("--mlt-source", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--gpu", action="store_true", help="require D3D11VA and measure direct delivery and CPU readback separately")
    parser.add_argument("--batches", action="store_true", help="include same-source layers and scrub")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    tests = args.build.resolve() / "Tests"
    media = tests / "Framework/media/executor_24fps_bframes_10s.mp4"
    perf = tests / "Performance"
    ff = ROOT / "Dependence/FFmpeg/windows/bin"
    exe = ff / "ffmpeg.exe"
    env = os.environ.copy()
    modes = ["default", "cache", "skip", "prefetch", "shared", "native"]
    meta = dict(source=version(ROOT), fixture=digest(media), platform=platform.platform(),
                processor=platform.processor(), seed=42, random=200, warmup=1,
                ffmpeg=subprocess.check_output([exe, "-version"], text=True).splitlines()[0],
                binary=digest(perf / "DecodeBenchmark.exe"))
    for dll in ff.glob("*.dll"):
        if digest(dll) != digest(perf / dll.name):
            raise ValueError(f"FFmpeg mismatch for {dll.name}")
    if args.mlt_build:
        mlt = args.mlt_build.resolve() / "out"
        env["MLT_DATA"] = str(mlt / "share/mlt")
        env["MLT_REPOSITORY"] = str(mlt / "lib/mlt")
        env["PATH"] = os.pathsep.join([str(mlt), str(ff), env["PATH"]])
        meta["mlt"] = version(args.mlt_source) if args.mlt_source else {}
        meta["mlt"].update(producer_cache=8, image_caches=[0, 16], threads=1, seek_threshold=64,
                           mute_on_pause=0, speed=1, scrub_keyframe=0, colorspace="BT.601")
        meta["mlt"]["module"] = digest(mlt / "lib/mlt/mltavformat.dll")
        modes.extend(["mlt", "mlt-cache"])
    if args.gpu:
        modes.extend(["gpu", "direct"])
    if args.batches:
        modes.append("batches")
        if args.mlt_build:
            modes.append("overlap")
    (args.out / "environment.json").write_text(json.dumps(meta, indent=2))
    images, audio = oracle(exe, media)
    baseline = None
    reports = []
    for trial in range(args.rounds + 1):
        for mode in modes:
            exe = perf / ("DecodeMLT.exe" if mode in ("mlt", "mlt-cache", "overlap") else "DecodeBenchmark.exe")
            path = args.out / f"{mode}-{trial}.csv"
            resources = execute([exe, media, "200", mode], path, env)
            with path.open(newline="") as data:
                rows = list(csv.DictReader(line for line in data if not line.startswith("[")))
            if mode in ("batches", "overlap"):
                result = batches(rows, images) if mode == "batches" else overlap(rows, images, baseline[300:])
                if trial:
                    reports.append(dict(mode=mode, trial=trial, **resources, groups=result))
                continue
            if len(rows) != 509:
                raise ValueError(f"incomplete run {path}")
            if baseline is None:
                baseline = rows
            for a, b in zip(baseline, rows):
                fields = ["phase", "target"]
                if mode not in ("mlt", "mlt-cache", "native"):
                    fields += ["image_hash", "audio_hash", "begin", "end"]
                if any(a[k] != b[k] for k in fields):
                    raise ValueError(f"{path} differs from default at {a['target']}")
            result = dict(mode=mode, trial=trial, **resources,
                          sequential=report(rows[:300], images, audio, mode),
                          seek=report(rows[300:], images, audio, mode))
            steady = rows[1:300]
            video = sum(int(r["video_us"]) for r in steady)
            sound = sum(int(r["audio_us"]) for r in steady)
            result["sequential"].update(steady_video_us=video, steady_audio_us=sound,
                                        steady_fps=round(len(steady) * 1e6 / (video + sound), 2))
            if mode in ("gpu", "direct"):
                if any(int(row["fallbacks"]) for row in rows):
                    raise ValueError(f"unexpected GPU fallback {path}")
                result["readback_bytes"] = sum(int(row["readback_bytes"]) for row in rows)
                for key in ("surfaces", "pool_bytes", "dxgi_local_bytes"):
                    result[key] = max(int(row[key]) for row in rows)
            if trial:
                reports.append(result)
                print(trial, mode, result["seek"]["total_us"], flush=True)
        (args.out / "summary.json").write_text(json.dumps(reports, indent=2))


if __name__ == "__main__":
    main()
