#!/usr/bin/env python3
"""
Master End-to-End Pipeline Orchestrator
Chains:
  1. Edge-TTS 48kHz stereo synthesis (synthesize_thai_tts.py)
  2. C++20 GPU/AVX2 video renderer (./build/render_thai_video)
  3. Optional YouTube Data API v3 upload (--upload-yt)
  4. Optional TikTok Content Posting API v2 upload (--upload-tt)
"""

import argparse
import os
import subprocess
import sys
from pathlib import Path

def resolve_thai_font() -> Path:
    candidates = [
        Path("/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf"),
        Path("/usr/share/fonts/opentype/noto/NotoSansThai-Bold.ttf"),
        Path("/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf"),
        Path("C:/Windows/Fonts/LeelawUI.ttf"),
    ]
    for p in candidates:
        if p.exists():
            return p
    raise FileNotFoundError("No Thai TTF/OTF font found. Pass --font explicitly.")

def run_step(cmd: list[str], env: dict[str, str] | None = None) -> None:
    print(f"\n>>> EXEC: {' '.join(cmd)}")
    subprocess.run(cmd, check=True, env=env)

def main() -> None:
    root_dir = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Run end-to-end Thai Affiliate Video Pipeline.")
    parser.add_argument("--storyboard", type=Path, default=root_dir / "storyboard_th.json")
    parser.add_argument("--assets-dir", type=Path, default=root_dir / "output")
    parser.add_argument("--out-dir", type=Path, default=root_dir / "output")
    parser.add_argument("--font", type=Path, default=None)
    parser.add_argument("--bg-music", type=Path, default=None)
    parser.add_argument("--voice", type=str, default="th-TH-PremwadeeNeural")
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--no-hw", action="store_true")
    parser.add_argument("--overwrite-tts", action="store_true")
    parser.add_argument("--upload-yt", action="store_true", help="Upload 16:9 & Shorts masters to YouTube")
    parser.add_argument("--upload-tt", action="store_true", help="Upload 9:16 master to TikTok Inbox")
    args = parser.parse_args()

    font_path = args.font or resolve_thai_font()
    renderer_bin = root_dir / "build" / ("render_thai_video.exe" if os.name == "nt" else "render_thai_video")
    if not renderer_bin.exists():
        raise FileNotFoundError(f"Compiled C++ renderer not found: {renderer_bin}")

    # Step 1: Synthesize 48kHz stereo Thai TTS tracks
    tts_cmd = [
        sys.executable,
        str(root_dir / "scripts" / "synthesize_thai_tts.py"),
        "--storyboard", str(args.storyboard),
        "--assets-dir", str(args.assets_dir),
        "--voice", args.voice,
    ]
    if args.overwrite_tts:
        tts_cmd.append("--overwrite")
    run_step(tts_cmd)

    # Step 2: Render 16:9 YouTube, 9:16 TikTok Shop, and 9:16 YouTube Shorts MP4 masters
    render_cmd = [
        str(renderer_bin),
        "--storyboard", str(args.storyboard),
        "--assets-dir", str(args.assets_dir),
        "--out-dir", str(args.out_dir),
        "--font", str(font_path),
        "--fps", str(args.fps),
    ]
    if args.bg_music and args.bg_music.exists():
        render_cmd += ["--bg-music", str(args.bg_music)]
    if args.no_hw:
        render_cmd.append("--no-hw")
    run_step(render_cmd)

    # Step 3: Optional YouTube Data API v3 upload
    if args.upload_yt:
        yt_script = root_dir / "scripts" / "upload_youtube_masters.py"
        if not yt_script.exists():
            raise FileNotFoundError(f"Missing uploader script: {yt_script}")
        run_step([
            sys.executable, str(yt_script),
            "--storyboard", str(args.storyboard),
            "--dist-dir", str(args.out_dir),
            "--client-secrets", str(root_dir / "secrets" / "client_secrets.json"),
            "--token-file", str(root_dir / "secrets" / "youtube_token.json"),
        ])

    # Step 4: Optional TikTok Content Posting API v2 upload
    if args.upload_tt:
        tt_script = root_dir / "scripts" / "upload_tiktok_shop.py"
        if not tt_script.exists():
            raise FileNotFoundError(f"Missing uploader script: {tt_script}")
        run_step([
            sys.executable, str(tt_script),
            "--storyboard", str(args.storyboard),
            "--video", str(args.out_dir / "tiktok_shop_9x16_master.mp4"),
            "--mode", "inbox",
        ])

    print("\n[PIPELINE COMPLETE] All requested stages succeeded.")

if __name__ == "__main__":
    main()
