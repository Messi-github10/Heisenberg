"""Reproduce the 30 fps timeline / 24 fps source experiment on Windows."""
import argparse
import csv
from collections import defaultdict
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import subprocess

if __package__:
    from . import build_paths
else:
    import build_paths

ROOT = build_paths.ROOT
SOFTWARE_MODES = ("default", "cache", "skip", "prefetch", "shared", "native")
GPU_MODES = ("gpu", "direct")
SEQUENTIAL = 300
FIXED_SEEKS = (240, 30, 31, 30, 299, 0, 59, 60, 61)
RANDOM_SEEKS = 200
SEEKS = len(FIXED_SEEKS) + RANDOM_SEEKS


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def version(path):
    def git(*args):
        return subprocess.check_output(["git", "-C", path, "-c", "core.safecrlf=false", *args], timeout=60)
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
        raw = subprocess.check_output([exe, "-v", "error", "-threads", "1", "-i", media, *args, "-"],
                                      timeout=60)
        if len(raw) < count * size:
            raise RuntimeError("fixture shorter than the expected timeline")
        return [fnv(raw[i * size:(i + 1) * size]) for i in range(count)]
    frames = decode(["-an", "-fps_mode", "passthrough", "-pix_fmt", "yuv420p", "-f", "rawvideo"],
                    240, 160 * 90 * 3 // 2)
    audio = decode(["-vn", "-ac", "1", "-ar", "44100", "-f", "f32le"], SEQUENTIAL, 1470 * 4)
    return frames, audio


def execute(command, path, env):
    metrics = path.with_suffix(".metrics.json")
    metrics.unlink(missing_ok=True)
    with path.open("wb") as output, path.with_suffix(".log").open("wb") as log:
        proc = subprocess.run([*command, "--metrics", metrics.name], cwd=path.parent,
                              stdout=output, stderr=log, env=env, timeout=120)
    if proc.returncode:
        message = f"decode exited with {proc.returncode}, see {path} and {log.name}"
        if proc.returncode == 1:
            raise RuntimeError(message)
        raise OSError(message)
    if not metrics.is_file():
        raise OSError(f"Missing {metrics}. Rebuild {command[0].stem} with Performance metrics.")
    resources = json.loads(metrics.read_text(encoding="utf-8"))
    return dict(cpu_ms=resources["cpu_ms"], peak_bytes=resources["peak_bytes"])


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
        if not 0 <= i < len(audio):
            raise ValueError(f"Invalid decode target {i}")
        target = i * 24 // 30
        image = int(r["image_hash"])
        if image == frames[target]:
            exact += 1
        elif target + 1 < len(frames) and image == frames[target + 1]:
            later += 1
        pcm += int(r["audio_hash"]) == audio[i]
        if int(r["valid"]) != 1:
            raise RuntimeError(f"{mode} failed at {i}")
    if mode not in ("mlt", "mlt-cache") and (exact != len(rows) or mode == "native" and pcm != len(rows)):
        raise RuntimeError(f"{mode} differs from FFmpeg, matched {exact} pictures and {pcm} native audio blocks")
    if sum(combined) <= 0 or min(videos) < 0 or min(sounds) < 0:
        raise ValueError(f"Invalid timing data for {mode}")
    return dict(n=len(rows), video_us=quantiles(videos), audio_us=quantiles(sounds),
                total_us=quantiles(combined), fps=round(len(rows) * 1e6 / sum(combined), 2),
                first_us=combined[0], pictures=exact, one_later=later,
                pcm=pcm if mode in ("native", "mlt", "mlt-cache") else None,
                counts={k: int(rows[-1][k]) for k in ("opens", "reopens", "seeks", "flushes",
                        "video_frames", "skip_packets", "prefetched", "retries", "video_hits", "audio_reused",
                        "audio_replays", "audio_seeks", "peak_packet_bytes", "fallbacks", "read_packets",
                        "packet_stalls", "packet_wait_ns") if k in rows[-1]})


def batch_report(rows, frames):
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
        if len(requests) != (11 if scrub else SEEKS) or len(layers) != len(requests) * int(layers[0]["layers"]):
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


def reference_hash(rows):
    sequential, seek = rows[:SEQUENTIAL], rows[SEQUENTIAL:]
    if any(row["phase"] != "sequential" or int(row["target"]) != i for i, row in enumerate(sequential)):
        raise RuntimeError("Unexpected sequential decode requests")
    if (any(row["phase"] != "seek" for row in seek) or
            any(int(row["target"]) != target for row, target in zip(seek, FIXED_SEEKS))):
        raise RuntimeError("Unexpected seek requests")
    # Include the decoded A/V in the comparison, but exclude all timings.
    fields = ("phase", "target", "expected", "actual", "begin", "end", "image_hash", "audio_hash")
    requests = [tuple(row[key] for key in fields) for row in rows]
    return hashlib.sha256(json.dumps(requests).encode()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    build_paths.add_build_arguments(parser)
    parser.add_argument("--mlt-build", type=Path)
    parser.add_argument("--mlt-source", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--gpu", action="store_true", help="require D3D11VA and measure direct delivery and CPU readback separately")
    parser.add_argument("--batches", action="store_true", help="include same-source layers and scrub")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    run(**vars(args))


def run(*, build, out, rounds, config=None, gpu=False, batches=False, mlt_build=None, mlt_source=None):
    out.mkdir(parents=True, exist_ok=True)
    paths = build_paths.BuildPaths(build, config)
    media = paths.decode_fixture
    perf = paths.decode
    ff = ROOT / "Dependence/FFmpeg/windows/bin"
    exe = ff / "ffmpeg.exe"
    env = os.environ.copy()
    modes = list(SOFTWARE_MODES)
    meta = dict(source=version(ROOT), fixture=digest(media), platform=platform.platform(),
                processor=platform.processor(), seed=42, random=RANDOM_SEEKS, warmup=1,
                ffmpeg=subprocess.check_output([exe, "-version"], text=True, timeout=15).splitlines()[0],
                binary=digest(perf / "DecodeBenchmark.exe"))
    meta["ffmpeg_dlls"] = {dll.name: digest(dll) for dll in ff.glob("*.dll")}
    for name, checksum in meta["ffmpeg_dlls"].items():
        if checksum != digest(perf / name):
            raise ValueError(f"FFmpeg mismatch for {name}")
    if mlt_build:
        mlt = mlt_build.resolve() / "out"
        env["MLT_DATA"] = str(mlt / "share/mlt")
        env["MLT_REPOSITORY"] = str(mlt / "lib/mlt")
        env["PATH"] = os.pathsep.join([str(mlt), str(ff), env["PATH"]])
        meta["mlt"] = version(mlt_source) if mlt_source else {}
        meta["mlt"].update(producer_cache=8, image_caches=[0, 16], threads=1, seek_threshold=64,
                           mute_on_pause=0, speed=1, scrub_keyframe=0, colorspace="BT.601")
        meta["mlt"]["module"] = digest(mlt / "lib/mlt/mltavformat.dll")
        modes.extend(["mlt", "mlt-cache"])
    if gpu:
        modes.extend(GPU_MODES)
    if batches:
        modes.append("batches")
        if mlt_build:
            modes.append("overlap")
    meta.update(modes=modes, rounds=rounds)
    (out / "environment.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    images, audio = oracle(exe, media)
    baseline = None
    reports = []
    for trial in range(rounds + 1):
        for mode in modes:
            exe = perf / ("DecodeMLT.exe" if mode in ("mlt", "mlt-cache", "overlap") else "DecodeBenchmark.exe")
            path = out / f"{mode}-{trial}.csv"
            resources = execute([exe, media, str(RANDOM_SEEKS), mode], path, env)
            with path.open(newline="") as data:
                rows = list(csv.DictReader(line for line in data if not line.startswith("[")))
            if mode in ("batches", "overlap"):
                result = batch_report(rows, images) if mode == "batches" else overlap(rows, images, baseline[SEQUENTIAL:])
                if trial:
                    reports.append(dict(mode=mode, trial=trial, **resources, groups=result))
                continue
            if len(rows) != SEQUENTIAL + SEEKS:
                raise ValueError(f"incomplete run {path}")
            if baseline is None:
                baseline = rows
                meta["output_hash"] = reference_hash(rows)
                (out / "environment.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
            fields = ["phase", "target"]
            if mode not in ("mlt", "mlt-cache", "native"):
                fields += ["image_hash", "audio_hash", "begin", "end"]
            for a, b in zip(baseline, rows):
                if any(a[k] != b[k] for k in fields):
                    raise RuntimeError(f"{path} differs from default at {a['target']}")
            result = dict(mode=mode, trial=trial, **resources,
                          sequential=report(rows[:SEQUENTIAL], images, audio, mode),
                          seek=report(rows[SEQUENTIAL:], images, audio, mode))
            steady = rows[1:SEQUENTIAL]
            video = sum(int(r["video_us"]) for r in steady)
            sound = sum(int(r["audio_us"]) for r in steady)
            if video + sound <= 0:
                raise ValueError(f"Invalid steady-state timing in {path}")
            result["sequential"].update(steady_video_us=video, steady_audio_us=sound,
                                        steady_fps=round(len(steady) * 1e6 / (video + sound), 2))
            if mode in ("gpu", "direct"):
                if any(int(row["fallbacks"]) for row in rows):
                    raise RuntimeError(f"unexpected GPU fallback {path}")
                result["readback_bytes"] = sum(int(row["readback_bytes"]) for row in rows)
                for key in ("surfaces", "pool_bytes", "dxgi_local_bytes"):
                    result[key] = max(int(row[key]) for row in rows)
            if trial:
                reports.append(result)
                print(trial, mode, result["seek"]["total_us"], flush=True)
        (out / "summary.json").write_text(json.dumps(reports, indent=2), encoding="utf-8")
    return meta, reports


if __name__ == "__main__":
    main()
