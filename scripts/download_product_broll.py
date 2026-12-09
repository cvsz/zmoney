#!/usr/bin/env python3
"""Download or stage product B-roll media into assets/."""

import argparse
import urllib.request
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description="Download B-roll media URLs into assets/.")
    parser.add_argument("--url", required=True, help="Direct media URL to download")
    parser.add_argument("--out", type=Path, required=True, help="Destination file path in assets/")
    args = parser.parse_args()

    args.out.parent.mkdir(parents=True, exist_ok=True)
    req = urllib.request.Request(args.url, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        args.out.write_bytes(resp.read())
    print(f"[OK] Downloaded {args.out} ({args.out.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
