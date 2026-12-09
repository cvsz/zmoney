#!/usr/bin/env python3
import argparse
import asyncio
import json
import shutil
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import List

import edge_tts

DEFAULT_THAI_VOICE = "th-TH-PremwadeeNeural"

@dataclass
class TtsJob:
    stem: str
    text: str
    voice: str
    rate: str
    pitch: str
    output_mp3: Path

def build_tts_jobs(
    sb: dict,
    assets_dir: Path,
    yt_voice: str,
    short_voice: str,
    yt_rate: str,
    short_rate: str,
    pitch: str,
) -> List[TtsJob]:
    jobs: List[TtsJob] = []

    for sc in sb.get("youtube_longform", {}).get("scenes", []):
        sid = int(sc["scene_id"])
        text = sc.get("voiceover_text", "").strip()
        if not text:
            continue
        stem = f"scene_{sid:02d}_tts"
        jobs.append(TtsJob(stem, text, yt_voice, yt_rate, pitch, assets_dir / f"{stem}.mp3"))

    tt_beats = sb.get("tiktok_shop_short", {}).get("beats", [])
    for bt in tt_beats:
        bid = int(bt["beat_id"])
        text = bt.get("voiceover_text", "").strip()
        if not text:
            continue
        stem = f"beat_{bid:02d}_tts"
        jobs.append(TtsJob(stem, text, short_voice, short_rate, pitch, assets_dir / f"{stem}.mp3"))

    cta_text = sb.get("youtube_shorts_repurpose", {}).get("final_cta_voiceover", "").strip()
    if tt_beats and cta_text:
        last_bid = int(tt_beats[-1]["beat_id"])
        stem = f"beat_{last_bid:02d}_yt_shorts_tts"
        jobs.append(TtsJob(stem, cta_text, short_voice, short_rate, pitch, assets_dir / f"{stem}.mp3"))

    return jobs

def transcode_to_48khz_stereo(raw_mp3: Path, final_mp3: Path, trim_silence: bool = True) -> float:
    final_mp3.parent.mkdir(parents=True, exist_ok=True)
    cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", str(raw_mp3)]
    if trim_silence:
        cmd += [
            "-af",
            "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-55dB,"
            "areverse,silenceremove=start_periods=1:start_duration=0.05:start_threshold=-55dB,areverse",
        ]
    cmd += ["-ar", "48000", "-ac", "2", "-c:a", "libmp3lame", "-b:a", "192k", str(final_mp3)]
    subprocess.run(cmd, check=True)

    probe = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries", "format=duration",
         "-of", "default=noprint_wrappers=1:nokey=1", str(final_mp3)],
        capture_output=True, text=True, check=True,
    )
    return float(probe.stdout.strip())

async def synthesize_single_job(
    job: TtsJob, tmp_dir: Path, sem: asyncio.Semaphore, overwrite: bool, trim_silence: bool
) -> None:
    if job.output_mp3.exists() and not overwrite:
        print(f"  [SKIP] {job.output_mp3.name} already exists")
        return

    async with sem:
        raw_path = tmp_dir / f"{job.stem}_raw.mp3"
        communicate = edge_tts.Communicate(text=job.text, voice=job.voice, rate=job.rate, pitch=job.pitch)
        await communicate.save(str(raw_path))
        dur_sec = await asyncio.to_thread(transcode_to_48khz_stereo, raw_path, job.output_mp3, trim_silence)
        print(f"  [OK] {job.output_mp3.name:<28} | {dur_sec:5.2f}s | 48kHz stereo | {job.voice}")

async def run_all_jobs(jobs: List[TtsJob], concurrency: int, overwrite: bool, trim_silence: bool) -> None:
    sem = asyncio.Semaphore(max(1, concurrency))
    with tempfile.TemporaryDirectory(prefix="thai_edge_tts_") as tmp:
        tmp_dir = Path(tmp)
        await asyncio.gather(*(synthesize_single_job(j, tmp_dir, sem, overwrite, trim_silence) for j in jobs))

def main() -> None:
    parser = argparse.ArgumentParser(description="Generate 48kHz stereo Thai TTS MP3 files from storyboard_th.json.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--assets-dir", type=Path, default=Path("output"))
    parser.add_argument("--voice", type=str, default=DEFAULT_THAI_VOICE)
    parser.add_argument("--yt-voice", type=str, default=None)
    parser.add_argument("--short-voice", type=str, default=None)
    parser.add_argument("--yt-rate", type=str, default="+4%")
    parser.add_argument("--short-rate", type=str, default="+10%")
    parser.add_argument("--pitch", type=str, default="+0Hz")
    parser.add_argument("--concurrency", type=int, default=3)
    parser.add_argument("--overwrite", action="store_true")
    parser.add_argument("--no-trim", action="store_true")
    args = parser.parse_args()

    if not shutil.which("ffmpeg") or not shutil.which("ffprobe"):
        raise RuntimeError("ffmpeg and ffprobe must be installed in PATH.")
    sb = json.loads(args.storyboard.read_text(encoding="utf-8"))
    jobs = build_tts_jobs(
        sb, args.assets_dir,
        args.yt_voice or args.voice,
        args.short_voice or args.voice,
        args.yt_rate, args.short_rate, args.pitch,
    )
    print(f"[Edge-TTS] Synthesizing {len(jobs)} Thai voiceover tracks into {args.assets_dir}/ ...")
    asyncio.run(run_all_jobs(jobs, args.concurrency, args.overwrite, not args.no_trim))

if __name__ == "__main__":
    main()
