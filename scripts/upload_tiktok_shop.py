#!/usr/bin/env python3
"""
TikTok Content Posting API v2 Uploader for 9:16 TikTok Shop Master.
Dry-run by default; pass --apply with TIKTOK_ACCESS_TOKEN set to upload.
"""

import argparse
import json
import os
from pathlib import Path


def build_tiktok_payload(sb: dict, mode: str) -> dict:
    tt = sb.get("tiktok_shop_short", {})
    caption = tt.get("caption", "")
    hashtags = tt.get("hashtags", [])
    commercial_label = tt.get("commercial_label_type", "branded_content")
    return {
        "post_info": {
            "title": caption[:150],
            "privacy_level": "SELF_ONLY" if mode == "inbox" else "PUBLIC_TO_EVERYONE",
            "disable_duet": False,
            "disable_comment": False,
            "disable_stitch": False,
            "brand_content_toggle": commercial_label == "branded_content",
            "brand_organic_toggle": commercial_label == "brand_organic",
        },
        "hashtags": hashtags,
        "mode": mode,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Upload 9:16 master to TikTok Content Posting API v2.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--video", type=Path, default=Path("dist/tiktok_shop_9x16_master.mp4"))
    parser.add_argument("--mode", choices=["inbox", "direct"], default="inbox")
    parser.add_argument("--apply", action="store_true", help="Execute actual TikTok API upload")
    args = parser.parse_args()

    if not args.video.exists():
        raise FileNotFoundError(f"Missing rendered video: {args.video}")

    sb = json.loads(args.storyboard.read_text(encoding="utf-8"))
    payload = build_tiktok_payload(sb, args.mode)
    print(
        f"[TIKTOK] Prepared: {args.video.name} | mode={args.mode} | "
        f"brand_content={payload['post_info']['brand_content_toggle']}"
    )

    if not args.apply:
        print("[DRY-RUN] Pass --apply with TIKTOK_ACCESS_TOKEN set to upload to TikTok.")
        return

    token = os.environ.get("TIKTOK_ACCESS_TOKEN", "").strip()
    if not token:
        raise RuntimeError("TIKTOK_ACCESS_TOKEN environment variable is required for --apply.")

    raise NotImplementedError("Live TikTok Content Posting API v2 upload is not yet wired.")


if __name__ == "__main__":
    main()
