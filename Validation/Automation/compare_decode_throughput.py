"""Compare saved Release executables on identical requests, rotating run order."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess

if __package__:
    from . import build_paths
else:
    import build_paths


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executables", nargs="+", type=Path)
    build_paths.add_build_arguments(parser)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--rounds", type=int, default=18)
    args = parser.parse_args()
    paths = build_paths.BuildPaths(args.build, args.config)
    media = paths.decode_fixture
    env = dict(os.environ, PATH=str(paths.decode) + os.pathsep + os.environ["PATH"])
    args.out.mkdir(parents=True, exist_ok=True)
    programs = [p.resolve() for p in args.executables]
    if len({p.stem for p in programs}) != len(programs) or args.rounds < 1:
        parser.error("Use unique executable names and positive rounds")
    reference = None
    measurements = {p.stem: [] for p in programs}
    for trial in range(args.rounds + 1):
        start = (trial - 1) % len(programs)
        order = programs[start:] + programs[:start]
        for exe in order:
            raw = args.out / f"{exe.stem}-{trial}.csv"
            with raw.open("wb") as stream:
                subprocess.run([exe, media, "0", "default"], stdout=stream, env=env,
                               check=True, timeout=30)
            rows = list(csv.DictReader(line for line in raw.read_text().splitlines()
                                       if not line.startswith("[")))
            result = [tuple(r[k] for k in ("phase", "target", "expected", "actual", "begin",
                                            "end", "image_hash", "audio_hash")) for r in rows]
            if reference is None:
                reference = result
            seq = [r for r in rows if r["phase"] == "sequential"]
            if (len(seq) != 300 or result != reference or
                    any(r["valid"] != "1" or r["expected"] != r["actual"] for r in rows)):
                raise ValueError(f"Incorrect output in {raw}")
            if trial:
                first = int(seq[0]["video_us"]) + int(seq[0]["audio_us"])
                video = sum(int(r["video_us"]) for r in seq[1:])
                audio = sum(int(r["audio_us"]) for r in seq[1:])
                measurements[exe.stem].append(dict(first_us=first, video_us=video, audio_us=audio,
                                                   fps=3e8 / (first + video + audio)))
    summary = {}
    for exe in programs:
        runs = measurements[exe.stem]
        summary[exe.stem] = dict(sha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                                 median={k: median(r[k] for r in runs) for k in runs[0]}, runs=runs)
        print(exe.stem, summary[exe.stem]["median"])
    (args.out / "comparison.json").write_text(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
