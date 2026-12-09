#!/usr/bin/env python3
"""Compatibility entry point that delegates media sequencing to C++."""

import argparse
import importlib
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from scripts.audio_quality import normalize_master_audio

_audio_quality_module = importlib.import_module(
    f"{__package__}.audio_quality" if __package__ else "audio_quality"
)
normalize_master_audio = _audio_quality_module.normalize_master_audio

ROOT_DIR = Path(__file__).resolve().parents[1]
BUILD_DIR = ROOT_DIR / "build"
_MASTER_TRACKS = {
    "youtube_16x9_master.mp4": ("youtube_longform", "scenes", "scene", "scene_id"),
    "tiktok_shop_9x16_master.mp4": ("tiktok_shop_short", "beats", "beat", "beat_id"),
    "youtube_shorts_9x16_master.mp4": ("tiktok_shop_short", "beats", "beat", "beat_id"),
}


def run_step(command: list[str], env: dict[str, str] | None = None) -> None:
    print(f"\n>>> EXEC: {' '.join(command)}")
    subprocess.run(command, check=True, env=env)


def _pipeline_cli() -> Path:
    executable = "media_pipeline_cli.exe" if os.name == "nt" else "media_pipeline_cli"
    path = BUILD_DIR / executable
    if not path.is_file():
        raise FileNotFoundError(f"Native media pipeline is missing; run `make cpp-build` first ({path})")
    return path


def run_quality_gates(
    dist_dir: Path,
    assets_dir: Path,
    fps: int,
    frames_out: Path = Path("/tmp/thai_video_frames"),
) -> dict[str, Any]:
    command = [
        str(_pipeline_cli()), "--qa-only", "--out-dir", str(dist_dir), "--assets-dir", str(assets_dir),
        "--fps", str(fps), "--frames-out", str(frames_out),
    ]
    subprocess.run(command, check=True)
    return json.loads((dist_dir / "qa_report.json").read_text(encoding="utf-8"))


def normalize_rendered_audio(dist_dir: Path) -> None:
    for filename in _MASTER_TRACKS:
        metrics = normalize_master_audio(dist_dir / filename)
        print(
            f"[AUDIO-QA] {filename}: {metrics['integrated_lufs']:.2f} LUFS, "
            f"{metrics['true_peak_dbtp']:.2f} dBTP"
        )


def main() -> None:
    parser = argparse.ArgumentParser(description="Run the native Thai video media pipeline.")
    parser.add_argument("--storyboard", type=Path, default=ROOT_DIR / "storyboard_th.json")
    parser.add_argument("--assets-dir", type=Path, default=ROOT_DIR / "assets")
    parser.add_argument("--out-dir", type=Path, default=ROOT_DIR / "dist")
    parser.add_argument("--frames-out", type=Path, default=Path("/tmp/thai_video_frames"))
    parser.add_argument("--font", type=Path)
    parser.add_argument("--bg-music", type=Path)
    parser.add_argument("--voice", default="th-TH-PremwadeeNeural")
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--python", default=sys.executable)
    parser.add_argument("--no-hw", action="store_true")
    parser.add_argument("--overwrite-tts", action="store_true")
    parser.add_argument("--upload-yt", action="store_true", help="Preview YouTube upload after all native QA gates pass")
    parser.add_argument("--upload-tt", action="store_true", help="Preview TikTok upload after all native QA gates pass")
    args = parser.parse_args()

    command = [
        str(_pipeline_cli()), "--storyboard", str(args.storyboard), "--assets-dir", str(args.assets_dir),
        "--out-dir", str(args.out_dir), "--frames-out", str(args.frames_out), "--python", args.python,
        "--voice", args.voice, "--fps", str(args.fps),
    ]
    if args.font:
        command.extend(["--font", str(args.font)])
    if args.bg_music and args.bg_music.exists():
        command.extend(["--bg-music", str(args.bg_music)])
    if args.no_hw:
        command.append("--no-hw")
    if args.overwrite_tts:
        command.append("--overwrite-tts")
    subprocess.run(command, check=True)

    if args.upload_yt:
        run_step([
            sys.executable, str(ROOT_DIR / "scripts" / "upload_youtube_masters.py"),
            "--storyboard", str(args.storyboard), "--dist-dir", str(args.out_dir),
            "--client-secrets", str(ROOT_DIR / "secrets" / "client_secrets.json"),
            "--token-file", str(ROOT_DIR / "secrets" / "youtube_token.json"),
        ])
    if args.upload_tt:
        run_step([
            sys.executable, str(ROOT_DIR / "scripts" / "upload_tiktok_shop.py"),
            "--storyboard", str(args.storyboard), "--video", str(args.out_dir / "tiktok_shop_9x16_master.mp4"),
            "--mode", "inbox",
        ])


if __name__ == "__main__":
    main()
