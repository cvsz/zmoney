#!/usr/bin/env python3
"""Verify rendered MP4 masters in dist/ using ffprobe."""

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

EXPECTED_MASTERS = {
    "youtube_16x9_master.mp4": (1920, 1080),
    "tiktok_shop_9x16_master.mp4": (1080, 1920),
    "youtube_shorts_9x16_master.mp4": (1080, 1920),
}


def probe_mp4(path: Path) -> dict:
    cmd = [
        "ffprobe", "-v", "error",
        "-show_entries", "stream=codec_type,codec_name,width,height,sample_rate",
        "-show_entries", "format=duration,size",
        "-of", "json",
        str(path),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True, check=True)
    return json.loads(res.stdout)


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify rendered MP4 masters in dist/.")
    parser.add_argument("--dist-dir", type=Path, default=Path("output"))
    args = parser.parse_args()

    if not shutil.which("ffprobe"):
        print("[ERROR] ffprobe not found in PATH.", file=sys.stderr)
        return 1

    failures = 0
    for filename, (exp_w, exp_h) in EXPECTED_MASTERS.items():
        path = args.dist_dir / filename
        if not path.exists():
            print(f"[FAIL] Missing master: {path}", file=sys.stderr)
            failures += 1
            continue

        info = probe_mp4(path)
        streams = info.get("streams", [])
        v_streams = [s for s in streams if s.get("codec_type") == "video"]
        a_streams = [s for s in streams if s.get("codec_type") == "audio"]
        dur = float(info.get("format", {}).get("duration", 0.0))

        if not v_streams or not a_streams or dur <= 0.0:
            print(f"[FAIL] Invalid streams or duration in {filename}", file=sys.stderr)
            failures += 1
            continue

        w, h = int(v_streams[0].get("width", 0)), int(v_streams[0].get("height", 0))
        if (w, h) != (exp_w, exp_h):
            print(f"[FAIL] {filename}: expected {exp_w}x{exp_h}, got {w}x{h}", file=sys.stderr)
            failures += 1
            continue

        print(f"[OK] {filename:<32} | {w}x{h} | {dur:5.2f}s | audio={a_streams[0].get('codec_name')}")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
