#!/usr/bin/env python3
"""Prune old .mp4 files in archive/ while preserving storyboard_th.json and qa_report.json."""

import argparse
import time
from pathlib import Path


def find_old_mp4s(archive_dir: Path, days: int, now: float | None = None) -> list[Path]:
    if not archive_dir.exists():
        return []
    cutoff = (now if now is not None else time.time()) - (days * 86400)
    return sorted(
        p for p in archive_dir.rglob("*.mp4")
        if p.is_file() and p.stat().st_mtime < cutoff
    )


def main() -> None:
    parser = argparse.ArgumentParser(description="Prune .mp4 files older than N days from archive/.")
    parser.add_argument("--archive-dir", type=Path, default=Path("archive"))
    parser.add_argument("--days", type=int, default=30)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--apply", action="store_true", help="Delete matching files (default is preview only)")
    args = parser.parse_args()

    targets = find_old_mp4s(args.archive_dir, args.days)
    if not targets:
        print(f"[PRUNE] No .mp4 files older than {args.days} days in {args.archive_dir}.")
        return

    for path in targets:
        if args.dry_run or not args.apply:
            print(f"[DRY-RUN] Would remove: {path}")
        else:
            path.unlink()
            print(f"[PRUNED] Removed: {path}")


if __name__ == "__main__":
    main()
