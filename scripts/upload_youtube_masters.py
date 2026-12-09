#!/usr/bin/env python3
"""
YouTube Data API v3 Uploader for 16:9 Long-Form & 9:16 Shorts Masters.
Dry-run by default; pass --apply with valid OAuth2 client_secrets.json to upload.
"""

import argparse
import importlib
import json
from pathlib import Path


def build_youtube_metadata(sb: dict, is_shorts: bool) -> dict:
    yt = sb.get("youtube_longform", {})
    compliance = sb.get("compliance_audit", {})
    title = yt.get("title", "Untitled Thai Review")
    if is_shorts:
        title = f"{title[:85]} #Shorts"
    description = yt.get("description_above_fold", "")
    if is_shorts:
        shorts_cta = sb.get("youtube_shorts_repurpose", {}).get("final_cta_on_screen", "")
        if shorts_cta:
            description = f"{shorts_cta}\n\n{description}".strip()
    return {
        "snippet": {
            "title": title[:100],
            "description": description,
            "defaultLanguage": "th",
            "defaultAudioLanguage": "th",
            "categoryId": "28",  # Science & Technology
        },
        "status": {
            "privacyStatus": "private",
            "selfDeclaredMadeForKids": False,
            "containsSyntheticMedia": bool(compliance.get("altered_synthetic_content_flag", False)),
        },
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Upload 16:9 and 9:16 Shorts masters to YouTube.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--dist-dir", type=Path, default=Path("dist"))
    parser.add_argument("--client-secrets", type=Path, default=Path("secrets/client_secrets.json"))
    parser.add_argument("--token-file", type=Path, default=Path("secrets/youtube_token.json"))
    parser.add_argument("--apply", action="store_true", help="Execute actual YouTube API upload")
    args = parser.parse_args()

    sb = json.loads(args.storyboard.read_text(encoding="utf-8"))
    targets = [
        (args.dist_dir / "youtube_16x9_master.mp4", build_youtube_metadata(sb, is_shorts=False)),
        (args.dist_dir / "youtube_shorts_9x16_master.mp4", build_youtube_metadata(sb, is_shorts=True)),
    ]

    for video_path, meta in targets:
        if not video_path.exists():
            raise FileNotFoundError(f"Missing rendered video: {video_path}")
        print(f"[YOUTUBE] Prepared: {video_path.name} | title={meta['snippet']['title']!r}")

    if not args.apply:
        print("[DRY-RUN] Pass --apply with valid OAuth2 credentials to upload to YouTube.")
        return

    if not args.client_secrets.exists():
        raise FileNotFoundError(
            f"Missing OAuth2 client secrets: {args.client_secrets}. "
            "Download from Google Cloud Console before running --apply."
        )

    try:
        google_requests = importlib.import_module("google.auth.transport.requests")
        google_credentials = importlib.import_module("google.oauth2.credentials")
        oauth_flow = importlib.import_module("google_auth_oauthlib.flow")
        google_discovery = importlib.import_module("googleapiclient.discovery")
        google_http = importlib.import_module("googleapiclient.http")
    except ImportError as exc:
        raise RuntimeError(
            "YouTube upload dependencies are missing; install scripts/requirements.txt"
        ) from exc

    scopes = ["https://www.googleapis.com/auth/youtube.upload"]
    creds = None
    if args.token_file.exists():
        creds = google_credentials.Credentials.from_authorized_user_file(str(args.token_file), scopes)
    if not creds or not creds.valid:
        if creds and creds.expired and creds.refresh_token:
            creds.refresh(google_requests.Request())
        else:
            flow = oauth_flow.InstalledAppFlow.from_client_secrets_file(str(args.client_secrets), scopes)
            creds = flow.run_local_server(port=0)
        args.token_file.parent.mkdir(parents=True, exist_ok=True)
        args.token_file.write_text(creds.to_json(), encoding="utf-8")

    youtube = google_discovery.build("youtube", "v3", credentials=creds)
    for video_path, meta in targets:
        media = google_http.MediaFileUpload(str(video_path), chunksize=8 * 1024 * 1024, resumable=True)
        req = youtube.videos().insert(part="snippet,status", body=meta, media_body=media)
        resp = None
        while resp is None:
            _, resp = req.next_chunk()
        print(f"[YOUTUBE] Uploaded {video_path.name} -> video_id={resp.get('id')}")


if __name__ == "__main__":
    main()
