#!/usr/bin/env python3
"""Compatibility entry point for the native C++ TTS adapter."""

import argparse
import os
import subprocess
import sys
from pathlib import Path


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Synthesize reviewed storyboard voiceovers through the native TTS adapter.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--assets-dir", type=Path, default=Path("assets"))
    parser.add_argument("--python", type=str, default=sys.executable,
                        help="Python interpreter containing the configured edge-tts provider")
    parser.add_argument("--voice", type=str, default="th-TH-PremwadeeNeural")
    parser.add_argument("--yt-voice", type=str, default=None)
    parser.add_argument("--short-voice", type=str, default=None)
    parser.add_argument("--yt-rate", type=str, default="+4%")
    parser.add_argument("--short-rate", type=str, default="+10%")
    parser.add_argument("--pitch", type=str, default="+0Hz")
    parser.add_argument("--concurrency", type=int, default=3)
    parser.add_argument("--overwrite", action="store_true")
    parser.add_argument("--no-trim", action="store_true")
    args = parser.parse_args()

    executable = "tts_adapter.exe" if os.name == "nt" else "tts_adapter"
    adapter = root / "build" / executable
    if not adapter.is_file():
        parser.error(f"native TTS adapter is missing; build it with `make cpp-build` ({adapter})")

    command = [
        str(adapter), "--storyboard", str(args.storyboard), "--assets-dir", str(args.assets_dir),
        "--python", args.python, "--voice", args.voice,
        "--yt-voice", args.yt_voice or args.voice,
        "--short-voice", args.short_voice or args.voice,
        "--yt-rate", args.yt_rate, "--short-rate", args.short_rate, "--pitch", args.pitch,
        "--concurrency", str(args.concurrency),
    ]
    if args.overwrite:
        command.append("--overwrite")
    if args.no_trim:
        command.append("--no-trim")
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
