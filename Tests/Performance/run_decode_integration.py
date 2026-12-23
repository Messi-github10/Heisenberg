"""Measure native presentation callback, verified export and cancellation over HTTP."""
import argparse
from array import array
import hashlib
import random
import urllib.request
import http.server
import json
import os
from pathlib import Path
import subprocess
import threading
import wave
import io
import time
import xml.etree.ElementTree as ET


# Optional external input. The relay forwards each chunk as it arrives over
# HTTPS, adding reproducible stalls without modifying system network settings.
URL = "https://raw.githubusercontent.com/jiaaro/pydub/master/test/data/test1.wav"
DIGEST = "b935e12085ff5d6828f756fa16188052cc65fc5d60fcd4a6e9138ece86530575"


def check_jitter(exe, out, trial, online):
    rng = random.Random(42 + trial)
    payload = bytearray()
    received = []
    done = threading.Event()
    frames = 320303
    length = frames * 4 + 44

    class Relay(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            try:
                self.send_response(200)
                self.send_header("Content-Type", "audio/wav")
                self.send_header("Content-Length", str(length))
                self.end_headers()
                if online:
                    source = urllib.request.urlopen(URL, timeout=12)
                else:
                    source = io.BytesIO()
                    with wave.open(source, "wb") as wav:
                        wav.setparams((2, 2, 32000, frames, "NONE", ""))
                        wav.writeframes(rng.randbytes(frames * 4))
                    source.seek(0)
                with source:
                    while len(payload) < length:
                        chunk = source.read(min(length - len(payload), rng.randrange(4096, 28672)))
                        if not chunk:
                            break
                        payload.extend(chunk)
                        time.sleep(0.13 if len(received) % 31 == 20 else rng.random() * 0.009)
                        self.wfile.write(chunk)
                        received.append(time.monotonic_ns())
            finally:
                done.set()

    target = out / f"jitter-{trial}.f32"
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Relay) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            address = f"http://127.0.0.1:{server.server_port}/jitter.wav"
            subprocess.run([exe, address, str(frames), "jitter", target], check=True, timeout=40)
            if not done.wait(5) or len(payload) != length:
                raise RuntimeError("Incomplete HTTP transfer")
        finally:
            server.shutdown()
            thread.join()
    digest = hashlib.sha256(payload).hexdigest()
    if online and digest != DIGEST:
        raise ValueError("Unexpected external WAV content")
    with wave.open(io.BytesIO(payload)) as wav:
        expected = array("f", (v / 32768 for v in array("h", wav.readframes(frames))))
    if target.read_bytes() != expected.tobytes():
        raise ValueError(f"PCM mismatch in {target}")
    target.unlink()
    gaps = [(b - a) // 1000 for a, b in zip(received, received[1:])]
    return dict(jitter_frames=frames, jitter_max_gap_us=max(gaps), jitter_sha256=digest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("cmake-build-release"))
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--online", action="store_true", help="relay a pinned external WAV over HTTPS")
    parser.add_argument("--gpu", action="store_true")
    parser.add_argument("--rounds", default=5, type=int)
    args = parser.parse_args()
    tests = args.build.resolve() / "Tests"
    memory = io.BytesIO()
    with wave.open(str(tests / "Framework/media/audio_long.wav")) as original, wave.open(memory, "wb") as output:
        output.setparams(original.getparams())
        output.writeframes(original.readframes(original.getnframes()) * 4)
    media = memory.getvalue()
    args.out.mkdir(parents=True, exist_ok=True)

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "audio/wav")
            self.send_header("Content-Length", str(len(media)))
            self.end_headers()
            try:
                for offset in range(0, 1280 * 1024, 16384):
                    self.wfile.write(media[offset:offset + 16384])
                    time.sleep(0.004)
                # Hold the last part until the client cancels its pending read.
                self.connection.settimeout(6)
                self.connection.recv(1)
            except OSError:
                pass

    results = []
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            for trial in range(args.rounds + 1):
                url = f"http://127.0.0.1:{server.server_port}/slow.wav"
                probe = subprocess.check_output([tests / "Performance/DecodeBenchmark.exe",
                                                 url, "0", "http"], timeout=10)
                row = {"http_cancel_us": int(probe.split(b"cancel_us,")[1].splitlines()[0])}
                row.update(check_jitter(tests / "Performance/DecodeBenchmark.exe", args.out, trial, args.online))
                if args.gpu:
                    device = subprocess.check_output([tests / "Performance/DecodeBenchmark.exe",
                        tests / "Framework/media/executor_24fps_bframes_10s.mp4", "0", "restart"], timeout=15)
                    create, recover = device.split(b"restart_us,")[1].splitlines()[0].split(b",")
                    row.update(recreate_device_us=int(create), recover_two_frames_us=int(recover))
                    removal = subprocess.check_output([tests / "Performance/DecodeBenchmark.exe",
                        tests / "Framework/media/executor_24fps_bframes_10s.mp4", "0", "removed"], timeout=15)
                    elapsed, reason = removal.split(b"removed_us,")[1].splitlines()[0].split(b",")
                    row.update(removed_us=int(elapsed), removed_hresult=int(reason))
                path = args.out.resolve() / f"integration-{trial}.xml"
                with path.with_suffix(".log").open("wb") as log:
                    subprocess.run([tests / "Framework/HeisenbergFrameworkTests.exe",
                                    "--gtest_filter=NativePreviewTest.RealWindowPresentsSourceAndTimelineOnRenderWorker:"
                                    "ExportEngineTest.H264AndH265ExportAndFullyDecode",
                                    f"--gtest_output=xml:{path}"], check=True, timeout=75,
                                   env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
                                   stdout=log, stderr=subprocess.STDOUT)
                row.update({node.get("name"): int(node.get("value")) for node in
                            ET.parse(path).iter("property") if node.get("name").endswith("_us")})
                if len(row) != (11 if args.gpu else 7):
                    raise RuntimeError(f"Missing measurement in {path}")
                if trial:
                    results.append(row)
                print(trial, row, flush=True)
        finally:
            server.shutdown()
            thread.join()
    (args.out / "integration.json").write_text(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
