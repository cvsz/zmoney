#!/usr/bin/env python3
"""Unified publisher for YouTube (16:9 + Shorts) and TikTok Shop (9:16)."""

import argparse
import importlib
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from scripts.run_pipeline import run_quality_gates

_run_pipeline_module = importlib.import_module(
    f"{__package__}.run_pipeline" if __package__ else "run_pipeline"
)
run_quality_gates = _run_pipeline_module.run_quality_gates


def main() -> int:
    parser = argparse.ArgumentParser(description="Publish QA-passed masters to YouTube and TikTok.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--dist-dir", type=Path, default=Path("dist"))
    parser.add_argument("--assets-dir", type=Path, default=Path("assets"))
    parser.add_argument("--frames-out", type=Path, default=Path("/tmp/thai_video_frames"))
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--apply", action="store_true", help="Execute live uploads (requires credentials)")
    args = parser.parse_args()

    run_quality_gates(args.dist_dir, args.assets_dir, args.fps, args.frames_out)

    scripts_dir = Path(__file__).resolve().parent
    yt_cmd = [
        sys.executable, str(scripts_dir / "upload_youtube_masters.py"),
        "--storyboard", str(args.storyboard),
        "--dist-dir", str(args.dist_dir),
    ]
    tt_cmd = [
        sys.executable, str(scripts_dir / "upload_tiktok_shop.py"),
        "--storyboard", str(args.storyboard),
        "--video", str(args.dist_dir / "tiktok_shop_9x16_master.mp4"),
    ]
    if args.apply:
        yt_cmd.append("--apply")
        tt_cmd.append("--apply")

    subprocess.run(yt_cmd, check=True)
    subprocess.run(tt_cmd, check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
