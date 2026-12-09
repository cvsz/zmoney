#!/usr/bin/env python3
"""Emit a release manifest JSON describing the current zmoney build and artifacts."""
from __future__ import annotations

import datetime as dt
import hashlib
import json
import platform
import subprocess
import sys
from pathlib import Path
from typing import Any

ROOT_DIR = Path(__file__).resolve().parent.parent


def _git(*args: str) -> str:
    try:
        return subprocess.run(
            ["git", *args],
            cwd=ROOT_DIR,
            capture_output=True,
            text=True,
            timeout=10,
            check=False,
        ).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def build_manifest() -> dict[str, Any]:
    dist_dir = ROOT_DIR / "dist"
    masters: list[dict[str, Any]] = []
    if dist_dir.is_dir():
        for mp4 in sorted(dist_dir.glob("*.mp4")):
            masters.append({
                "name": mp4.name,
                "size_bytes": mp4.stat().st_size,
                "sha256": _sha256(mp4),
            })

    return {
        "project": "zmoney",
        "generated_at": dt.datetime.now(dt.timezone.utc).isoformat(),  # noqa: UP017 - Python 3.10 compatibility
        "git_commit": _git("rev-parse", "HEAD") or "unknown",
        "git_branch": _git("rev-parse", "--abbrev-ref", "HEAD") or "unknown",
        "python_version": platform.python_version(),
        "platform": platform.platform(),
        "masters": masters,
    }


def main() -> int:
    print(json.dumps(build_manifest(), indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
