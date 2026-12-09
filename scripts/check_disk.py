#!/usr/bin/env python3
"""Disk usage and retention check for zmoney assets/ and dist/ directories."""
from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent


def check_disk(min_free_gb: float = 1.0) -> dict:
    usage = shutil.disk_usage(ROOT_DIR)
    free_gb = round(usage.free / (1024**3), 2)
    total_gb = round(usage.total / (1024**3), 2)
    return {
        "ok": free_gb >= min_free_gb,
        "free_gb": free_gb,
        "total_gb": total_gb,
        "min_free_gb": min_free_gb,
    }


def main() -> int:
    report = check_disk()
    print(json.dumps(report, indent=2))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
