#!/usr/bin/env python3
"""Process a queue file of product names/URLs through the Thai video pipeline."""

import argparse
import subprocess
import sys
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description="Process product queue file.")
    parser.add_argument("--queue-file", type=Path, required=True)
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    if not args.queue_file.exists():
        raise FileNotFoundError(f"Queue file not found: {args.queue_file}")

    items = [line.strip() for line in args.queue_file.read_text(encoding="utf-8").splitlines() if line.strip()]
    print(f"[QUEUE] Loaded {len(items)} item(s) from {args.queue_file}")
    if args.dry_run:
        for idx, item in enumerate(items, 1):
            print(f"  [{idx}] {item}")
        return

    scripts_dir = Path(__file__).resolve().parent
    for item in items:
        subprocess.run([sys.executable, str(scripts_dir / "generate_storyboard_th.py"), "--product-name", item], check=True)
        subprocess.run([sys.executable, str(scripts_dir / "run_pipeline.py")], check=True)


if __name__ == "__main__":
    main()
