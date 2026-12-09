#!/usr/bin/env python3
"""Compatibility entry point for native FFmpeg review-frame extraction."""

import argparse
import os
import subprocess
from pathlib import Path


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Extract contact sheets and review frames from MP4 masters.")
    parser.add_argument("--dist-dir", type=Path, default=Path("dist"))
    parser.add_argument("--frames-out", type=Path, default=Path("/tmp/thai_video_frames"))
    parser.add_argument("--fps", type=int, default=30)
    args = parser.parse_args()

    executable = "image_luma_cli.exe" if os.name == "nt" else "image_luma_cli"
    cli = root / "build" / executable
    if not cli.is_file():
        parser.error(f"native frame extractor is missing; build it with `make cpp-build` ({cli})")
    return subprocess.run(
        [str(cli), "extract", str(args.dist_dir), str(args.frames_out), str(args.fps)], check=False,
    ).returncode


if __name__ == "__main__":
    raise SystemExit(main())
