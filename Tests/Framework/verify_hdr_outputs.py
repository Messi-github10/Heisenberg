"""Generate or independently verify Heisenberg's HDR regression deliverables.

Python 3.10+, no third-party modules. Run --help for the build and FFmpeg paths.
The MP4 parser handles the single video track produced by these test fixtures.
"""
import argparse
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory

ROOT = next((p for p in Path(__file__).resolve().parents
             if (p / "Framework/RenderEngine/ColorManagement").is_dir()), Path.cwd())
TAGS = ("pix_fmt", "color_primaries", "color_transfer", "color_space", "color_range")
SDR = ("yuv420p", "bt709", "bt709", "bt709", "tv")
PQ = ("yuv420p10le", "bt2020", "smpte2084", "bt2020nc", "tv")
HLG = ("yuv420p10le", "bt2020", "arib-std-b67", "bt2020nc", "tv")
MASTERING = {
    "red_x": "0.708", "red_y": "0.292", "green_x": "0.170", "green_y": "0.797",
    "blue_x": "0.131", "blue_y": "0.046", "white_point_x": "0.3127",
    "white_point_y": "0.3290", "min_luminance": "0.005", "max_luminance": "1000",
}
LIGHT = {"max_content": 1000, "max_average": 400}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def generate(out, build, hardware):
    """Only collect files belonging to this invocation, even with a shared build."""
    out.mkdir(parents=True, exist_ok=False)
    with TemporaryDirectory(dir=out) as temp:
        def run(target, tests):
            env = dict(os.environ, TMP=temp, TEMP=temp, BERG_KEEP_HDR_SAMPLES="1",
                       QT_QPA_PLATFORM="offscreen")
            if hardware:
                env["BERG_TEST_HDR_HW"] = "1"
            else:
                env.pop("BERG_TEST_HDR_HW", None)
            exe = build / "Tests/Framework" / f"Heisenberg{target}Tests.exe"
            with (out / f"{target}.log").open("wb") as log:
                subprocess.run([exe, "--gtest_filter=" + ":".join(tests)], cwd=build,
                               env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

        run("Framework", ["HdrTest." + test for test in [
            "MultiTargetMain10", "PortableMixed*", "PerFrame*", "Vivid*", "Reordered*"]])
        if hardware:
            run("ResourceInterop", ["*Main10Delivery.PqAndHlg*"])

        root = Path(temp)
        inputs = out / "Inputs"
        inputs.mkdir()
        if hardware:
            shutil.copy2(build / "Tests/Framework/media/pq-ramp.mp4", inputs)
        for name in ["source0.mp4", "source1.mp4", "Vivid-HLG.mp4", "Bframes.mp4"]:
            shutil.copy2(next(root.glob("*/" + name)), inputs / name)
        multi = next(root.glob("*/3.mp4")).parent
        retimed = next(root.glob("*/source0.mp4")).parent
        for i, name in enumerate(["SDR", "PQ", "HLG", "HDR10"]):
            shutil.copy2(multi / f"{i}.mp4", out / f"{name}.mp4")
            if i < 2:
                shutil.copy2(retimed / f"{i}.mp4", out / f"Retimed-{name}.mp4")
        project = next(root.glob("*/Mixed.berg"))
        shutil.copytree(project, out / project.name)
        for clip in [*project.parent.glob("Mixed-*.mp4"), *root.glob("berg-hdr-gpu-*/*.mp4")]:
            shutil.copy2(clip, out / clip.name)


def boxes(data):
    pos = 0
    while pos < len(data):
        size, name = struct.unpack_from(">I4s", data, pos)
        header = 8
        if size == 1:
            size, = struct.unpack_from(">Q", data, pos + 8)
            header = 16
        if size == 0:
            size = len(data) - pos
        require(header <= size <= len(data) - pos, f"Invalid box {name} at {pos}")
        yield name, data[pos + header:pos + size]
        pos += size


def container(path, tags, hdr10):
    chunk = path.read_bytes()
    for name in [b"moov", b"trak", b"mdia", b"minf", b"stbl", b"stsd"]:
        chunk = next(data for key, data in boxes(chunk) if key == name)
    (codec, sample), = boxes(chunk[8:])
    require(codec in (b"hev1", b"hvc1"), f"Unexpected MP4 sample type {codec}")
    atoms = dict(boxes(sample[78:]))
    color = atoms[b"colr"]
    require(color[:4] == b"nclx", "MP4 missing nclx description")
    values = struct.unpack_from(">HHHB", color, 4)
    expected = (1, 1, 1, 0) if tags == SDR else (9, 18 if tags == HLG else 16, 9, 0)
    require(values == expected, f"MP4 nclx {values} expected {expected}")
    for name in [b"mdcv", b"clli"]:
        require((name in atoms) == hdr10, f"Incorrect presence of {name}")
    if hdr10:
        require(struct.unpack(">8H2I", atoms[b"mdcv"]) == (
            8500, 39850, 6550, 2300, 35400, 14600, 15635, 16450, 10000000, 50), "MP4 mastering")
        require(struct.unpack(">HH", atoms[b"clli"]) == (1000, 400), "MP4 content light")
    return {"sample_entry": codec.decode(), "nclx": values, "mdcv_and_clli": hdr10}


def verify_metadata(description, hdr10, location):
    found = set()
    for side in description.get("side_data_list", []):
        name = side["side_data_type"].lower()
        require(not any(word in name for word in
                        ("dynamic hdr", "hdr10+", "dolby", "dovi", "vivid", "2094")),
                f"{location} contains {name}")
        for keyword, fields in [("mastering display", MASTERING), ("content light", LIGHT)]:
            if keyword in name:
                require(hdr10, f"Unexpected {keyword} in {location}")
                for key, value in fields.items():
                    require(Fraction(side[key]) == Fraction(value), f"{location} invalid {key}")
                found.add(keyword)
    return found


def probe(ffprobe, path, tags, hdr10, count):
    info = json.loads(subprocess.check_output([
        ffprobe, "-v", "error", "-select_streams", "v:0", "-show_streams",
        "-show_frames", "-of", "json", path]))
    stream, = info["streams"]
    profile = "Main" if tags == SDR else "Main 10"
    require(stream["codec_name"] == "hevc" and stream["profile"] == profile,
            f"{path.name} profile or codec")
    require(len(info["frames"]) == count, f"{path.name} frame count")
    found = set()
    for i, item in enumerate([stream, *info["frames"]], start=-1):
        location = f"{path.name} " + ("stream" if i < 0 else f"frame {i}")
        actual = tuple(item.get(tag) for tag in TAGS)
        require(actual == tags, f"{location} {actual} expected {tags}")
        meta = verify_metadata(item, hdr10, location)
        if i >= 0:
            found.update(meta)
    if hdr10:
        require(len(found) == 2, f"{path.name} missing static metadata on decoded frames")
    return {"frames": count, "profile": profile, **dict(zip(TAGS, tags)),
            "verified_static": sorted(found), "dynamic_frames": 0}


def neutral_nits(code, tags):
    """Nominal neutral display signal, independent of OCIO, GPU, or the monitor."""
    if tags == SDR:
        return 100 * (max(0, code - 16) / 219) ** 2.4
    v = max(0, code - 64) / 876
    if tags == PQ:
        z = v ** (32 / 2523)
        r = max(z - 3424 / 4096, 0) / (2413 / 128 - (2392 / 128) * z)
        return 10000 * r ** (16384 / 2610)
    scene = v * v / 3 if v <= .5 else (math.exp((v - .55991073) / .17883277) + .28466892) / 12
    return 1000 * scene ** 1.2


def verify(ffmpeg, ffprobe, path, annex):
    label = path.stem.upper().split("-")[-1]
    tags = {"PQ": PQ, "HDR10": PQ, "HLG": HLG, "SDR": SDR}[label]
    count = 216 if path.stem.startswith("Mixed-") else 12 if path.stem.startswith("Retimed-") else 6
    hdr10 = label == "HDR10"
    result = {"container": container(path, tags, hdr10)}
    raw = annex / (path.stem + ".hevc")
    subprocess.run([ffmpeg, "-v", "error", "-y", "-i", path, "-map", "0:v:0",
                    "-c", "copy", "-bsf:v", "hevc_mp4toannexb", "-f", "hevc", raw], check=True)
    result["mp4"] = probe(ffprobe, path, tags, hdr10, count)
    result["annex_b"] = probe(ffprobe, raw, tags, hdr10, count)
    if count == 6:
        pixels = subprocess.check_output([ffmpeg, "-v", "error", "-i", raw, "-map", "0:v:0",
                                          "-f", "rawvideo", "-pix_fmt", tags[0], "-"])
        step = 1 if tags == SDR else 2
        stride = 320 * 192 * 3 * step // 2
        require(len(pixels) == count * stride, f"{path.name} unexpected raw frame size")
        result["decoded_luma"] = []
        result["neutral_nits"] = []
        for n in range(count):
            samples = [struct.unpack_from("<B" if step == 1 else "<H", pixels,
                       stride * n + step * (320 * 96 + x))[0] for x in range(20, 320, 40)]
            require(all(x < y for x, y in zip(samples, samples[1:])),
                    f"{path.name} frame {n} merged highlight {samples}")
            require(samples[-1] > (850 if tags == HLG else 680 if tags == PQ else 220),
                    f"{path.name} clipped highlights {samples}")
            levels = [round(neutral_nits(y, tags), 3) for y in samples]
            if tags != SDR:
                require(levels[-1] > 800 and levels[-2] > 700, f"{path.name} lost HDR levels {levels}")
            result["decoded_luma"].append(samples)
            result["neutral_nits"].append(levels)
    print(f"{path.name}: {count} frames MP4 + Annex B, {tags[0]}, {tags[2]}")
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("samples", type=Path, help="Sample directory. Must be new with --generate.")
    cli.add_argument("--generate", action="store_true", help="Run the regression fixtures first")
    cli.add_argument("--hardware", action="store_true",
                     help="Require NVENC and AMF outputs. With --generate also require D3D11VA for Mixed.")
    cli.add_argument("--build", type=Path, default=ROOT / "cmake-build-release")
    cli.add_argument("--tools", type=Path, default=ROOT / "Dependence/FFmpeg/windows/bin")
    args = cli.parse_args()
    out = args.samples.resolve()
    if args.generate:
        generate(out, args.build.resolve(), args.hardware)
    required = ["SDR", "PQ", "HLG", "HDR10", "Retimed-SDR", "Retimed-PQ",
                "Mixed-SDR", "Mixed-PQ", "Mixed-HLG"]
    if args.hardware:
        required += ["nvenc-pq", "nvenc-hlg", "amf-pq", "amf-hlg"]
    for name in required:
        require((out / f"{name}.mp4").is_file(), f"Missing {name} sample")
    project = out / "Mixed.berg"
    media = json.loads((project / "media.json").read_text(encoding="utf-8"))
    entries = media["entries"]
    require(len(entries) == 5 and (project / "project.json").is_file(), "Incomplete demo project")
    for entry in entries:
        path = (project / entry["source"]["project"]["relativePath"]).resolve()
        require(path.is_relative_to(project) and path.is_file(), f"Missing local media {entry['name']}")
    annex = out / "AnnexB"
    annex.mkdir(exist_ok=True)
    ffmpeg = args.tools / "ffmpeg.exe"
    ffprobe = args.tools / "ffprobe.exe"
    report = {mp4.name: verify(ffmpeg, ffprobe, mp4, annex) for mp4 in sorted(out.glob("*.mp4"))}
    (out / "verification.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Verified {len(report)} outputs, {sum(r['mp4']['frames'] for r in report.values())} frames each pass")


if __name__ == "__main__":
    main()
