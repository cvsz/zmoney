#!/usr/bin/env python3
"""Extract contact sheets (contact_16x9.jpg and contact_9x16.jpg) from rendered MP4 masters."""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path


def build_contact_sheet(video_path: Path, out_jpg: Path, cols: int, rows: int, width: int) -> None:
    out_jpg.parent.mkdir(parents=True, exist_ok=True)
    vf = f"fps=1/5,scale={width}:-1,tile={cols}x{rows}"
    cmd = [
        "ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-i", str(video_path),
        "-frames:v", "1",
        "-vf", vf,
        str(out_jpg),
    ]
    subprocess.run(cmd, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate contact sheets from dist/ MP4 masters.")
    parser.add_argument("--dist-dir", type=Path, default=Path("output"))
    parser.add_argument("--frames-out", type=Path, default=Path("/tmp/thai_video_frames"))
    args = parser.parse_args()

    if not shutil.which("ffmpeg"):
        print("[ERROR] ffmpeg not found in PATH.", file=sys.stderr)
        return 1

    targets = [
        (args.dist_dir / "youtube_16x9_master.mp4", args.frames_out / "contact_16x9.jpg", 3, 2, 640),
        (args.dist_dir / "tiktok_shop_9x16_master.mp4", args.frames_out / "contact_9x16.jpg", 2, 2, 540),
    ]
    for vid, out_jpg, cols, rows, w in targets:
        if not vid.exists():
            print(f"[SKIP] Missing {vid}")
            continue
        build_contact_sheet(vid, out_jpg, cols, rows, w)
        print(f"[OK] Generated {out_jpg}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
