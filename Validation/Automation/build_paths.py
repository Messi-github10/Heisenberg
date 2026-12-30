"""Resolve CMake outputs for the CLI and standalone validation scripts."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def default_build():
    release = ROOT / "build/release"
    alternate = ROOT / "cmake-build-release"
    if not (release / "CMakeCache.txt").exists() and (alternate / "CMakeCache.txt").exists():
        return alternate
    return release


def add_build_arguments(parser):
    parser.add_argument("--build", type=Path, default=default_build(), help="CMake build directory")
    parser.add_argument("--config", help="configuration subdirectory for multi-config builds")


class BuildPaths:
    def __init__(self, build, config=None):
        root = build.resolve() / "Validation"
        self.media = root / "Fixtures/media"
        self.decode_fixture = self.media / "executor_24fps_bframes_10s.mp4"
        self.framework = root / "UnitTests/Framework" / (config or "")
        self.decode = root / "Benchmarks/Decode" / (config or "")
        self.export = root / "Benchmarks/Export" / (config or "")
