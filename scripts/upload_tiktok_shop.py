#!/usr/bin/env python3
"""Dry-run or upload a reviewed MP4 to TikTok's Content Posting API."""

import argparse
import json
import math
import os
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

API_ROOT = "https://open.tiktokapis.com/v2/post/publish"
MAX_VIDEO_BYTES = 4 * 1024 * 1024 * 1024
MIN_CHUNK_BYTES = 5 * 1024 * 1024
MAX_CHUNK_BYTES = 64 * 1024 * 1024


class _NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


_HTTP = urllib.request.build_opener(_NoRedirectHandler())


def build_tiktok_payload(sb: dict, mode: str) -> dict:
    tt = sb.get("tiktok_shop_short", {})
    compliance = sb.get("compliance_audit", {})
    caption = str(tt.get("caption", ""))
    commercial_label = tt.get("commercial_label_type", "branded_content")
    if commercial_label not in {"branded_content", "brand_organic", "none"}:
        raise ValueError("Unsupported commercial_label_type in storyboard")
    return {
        "post_info": {
            "title": _truncate_utf16(caption, 2200),
            "privacy_level": "SELF_ONLY",
            "disable_duet": False,
            "disable_comment": False,
            "disable_stitch": False,
            "brand_content_toggle": commercial_label == "branded_content",
            "brand_organic_toggle": commercial_label == "brand_organic",
            "is_aigc": bool(compliance.get("altered_synthetic_content_flag", False)),
        },
        "hashtags": tt.get("hashtags", []),
        "mode": mode,
    }


def _truncate_utf16(value: str, max_units: int) -> str:
    out: list[str] = []
    units = 0
    for char in value:
        char_units = 2 if ord(char) > 0xFFFF else 1
        if units + char_units > max_units:
            break
        out.append(char)
        units += char_units
    return "".join(out)


def chunk_layout(video_size: int) -> tuple[int, int]:
    if video_size <= 0 or video_size > MAX_VIDEO_BYTES:
        raise ValueError("Video size must be between 1 byte and TikTok's 4 GB limit")
    if video_size < MIN_CHUNK_BYTES:
        return video_size, 1
    chunk_count = math.ceil(video_size / MAX_CHUNK_BYTES)
    chunk_size = math.ceil(video_size / chunk_count)
    if chunk_size > MAX_CHUNK_BYTES or chunk_size < MIN_CHUNK_BYTES:
        raise ValueError("Video cannot be divided into supported upload chunks")
    return chunk_size, math.ceil(video_size / chunk_size)


def _api_json(url: str, token: str, payload: dict | None = None) -> dict[str, Any]:
    body = json.dumps(payload or {}).encode("utf-8")
    request = urllib.request.Request(
        url,
        data=body,
        headers={
            "Authorization": "Bearer " + token,
            "Content-Type": "application/json; charset=UTF-8",
        },
        method="POST",
    )
    try:
        with _HTTP.open(request, timeout=30) as response:
            result = json.loads(response.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        raise RuntimeError(f"TikTok API request failed (HTTP {exc.code})") from None
    except (urllib.error.URLError, TimeoutError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise RuntimeError(f"TikTok API request failed ({type(exc).__name__})") from None
    error = result.get("error", {})
    if error.get("code") != "ok":
        code = str(error.get("code", "unknown"))[:80]
        raise RuntimeError(f"TikTok API rejected the request (code: {code})")
    return result


def _validate_upload_url(upload_url: str) -> None:
    parsed = urllib.parse.urlsplit(upload_url)
    host = (parsed.hostname or "").lower()
    approved_host = host == "open-upload.tiktokapis.com" or (
        host.startswith("upload.") and host.endswith(".tiktokapis.com")
    )
    if parsed.scheme != "https" or not approved_host or parsed.username or parsed.password or not parsed.query:
        raise RuntimeError("TikTok returned an invalid upload URL")


def _upload_video_chunks(video_path: Path, upload_url: str, chunk_size: int, chunk_count: int, video_size: int) -> None:
    _validate_upload_url(upload_url)
    mime_type = "video/quicktime" if video_path.suffix.lower() == ".mov" else "video/mp4"
    offset = 0
    try:
        with video_path.open("rb") as video:
            for index in range(chunk_count):
                chunk = video.read(chunk_size)
                if not chunk:
                    raise RuntimeError("Video changed or ended during upload")
                start = offset
                end = start + len(chunk) - 1
                request = urllib.request.Request(
                    upload_url,
                    data=chunk,
                    headers={
                        "Content-Type": mime_type,
                        "Content-Length": str(len(chunk)),
                        "Content-Range": f"bytes {start}-{end}/{video_size}",
                    },
                    method="PUT",
                )
                try:
                    with _HTTP.open(request, timeout=120) as response:
                        expected_status = 201 if index == chunk_count - 1 else 206
                        if response.status != expected_status:
                            raise RuntimeError(f"TikTok upload chunk failed (HTTP {response.status})")
                        response.read()
                except urllib.error.HTTPError as exc:
                    raise RuntimeError(f"TikTok upload chunk failed (HTTP {exc.code})") from None
                except (urllib.error.URLError, TimeoutError) as exc:
                    raise RuntimeError(f"TikTok upload chunk failed ({type(exc).__name__})") from None
                offset += len(chunk)
            if offset != video_size or video.read(1):
                raise RuntimeError("Uploaded byte count did not match the initialized video size")
    except OSError as exc:
        raise RuntimeError(f"Could not read video during upload ({type(exc).__name__})") from None


def upload_video(video_path: Path, sb: dict, mode: str, token: str) -> str:
    if mode not in {"inbox", "direct"}:
        raise ValueError("Unsupported TikTok upload mode")
    if not token:
        raise RuntimeError("TIKTOK_ACCESS_TOKEN environment variable is required for --apply")
    video_size = video_path.stat().st_size
    chunk_size, chunk_count = chunk_layout(video_size)
    source_info = {
        "source": "FILE_UPLOAD",
        "video_size": video_size,
        "chunk_size": chunk_size,
        "total_chunk_count": chunk_count,
    }

    if mode == "inbox":
        endpoint = f"{API_ROOT}/inbox/video/init/"
        body = {"source_info": source_info}
    else:
        creator = _api_json(f"{API_ROOT}/creator_info/query/", token).get("data", {})
        privacy_options = creator.get("privacy_level_options", [])
        if "SELF_ONLY" not in privacy_options:
            raise RuntimeError("Creator settings do not permit the required private visibility")
        payload = build_tiktok_payload(sb, mode)
        payload["post_info"]["privacy_level"] = "SELF_ONLY"
        payload["post_info"]["disable_comment"] = bool(creator.get("comment_disabled", False))
        payload["post_info"]["disable_duet"] = bool(creator.get("duet_disabled", False))
        payload["post_info"]["disable_stitch"] = bool(creator.get("stitch_disabled", False))
        endpoint = f"{API_ROOT}/video/init/"
        body = {"post_info": payload["post_info"], "source_info": source_info}

    response = _api_json(endpoint, token, body)
    data = response.get("data", {})
    publish_id = data.get("publish_id")
    upload_url = data.get("upload_url")
    if not isinstance(publish_id, str) or not publish_id:
        raise RuntimeError("TikTok response did not include a publish identifier")
    if not isinstance(upload_url, str) or not upload_url:
        raise RuntimeError("TikTok response did not include an upload URL")
    _upload_video_chunks(video_path, upload_url, chunk_size, chunk_count, video_size)
    return publish_id


def main() -> None:
    parser = argparse.ArgumentParser(description="Upload the TikTok Shop MP4 to TikTok's Content Posting API.")
    parser.add_argument("--storyboard", type=Path, default=Path("storyboard_th.json"))
    parser.add_argument("--video", type=Path, default=Path("dist/tiktok_shop_9x16_master.mp4"))
    parser.add_argument("--mode", choices=["inbox", "direct"], default="inbox")
    parser.add_argument("--apply", action="store_true", help="Upload to TikTok; requires a valid user access token")
    args = parser.parse_args()

    if not args.video.is_file():
        raise FileNotFoundError(f"Missing rendered video: {args.video}")
    storyboard = json.loads(args.storyboard.read_text(encoding="utf-8"))
    payload = build_tiktok_payload(storyboard, args.mode)
    video_size = args.video.stat().st_size
    _chunk_size, chunk_count = chunk_layout(video_size)
    print(
        f"[TIKTOK] Prepared: {args.video.name} | mode={args.mode} | "
        f"privacy=SELF_ONLY | chunks={chunk_count} | size={video_size} bytes | "
        f"brand_content={payload['post_info']['brand_content_toggle']}"
    )

    if not args.apply:
        print("[DRY-RUN] No network request sent. Pass --apply to upload using TIKTOK_ACCESS_TOKEN.")
        return

    publish_id = upload_video(
        args.video,
        storyboard,
        args.mode,
        os.environ.get("TIKTOK_ACCESS_TOKEN", "").strip(),
    )
    if args.mode == "inbox":
        print("[TIKTOK] Video uploaded to the creator inbox. Open TikTok to review and finish the post.")
    else:
        print("[TIKTOK] Direct post submitted with private visibility.")
    print(f"[TIKTOK] Upload task id: {publish_id}")


if __name__ == "__main__":
    main()
