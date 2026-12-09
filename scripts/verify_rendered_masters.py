#!/usr/bin/env python3
"""Compatibility entry point for native stream, provenance, and audio verification."""

import argparse
import os
import subprocess
from pathlib import Path


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Verify rendered MP4 masters and their source provenance.")
    parser.add_argument("--dist-dir", type=Path, default=Path("dist"))
    parser.add_argument("--assets-dir", type=Path, default=Path("assets"))
    parser.add_argument("--expected-fps", type=int, default=30)
    args = parser.parse_args()

    executable = "media_qa_cli.exe" if os.name == "nt" else "media_qa_cli"
    cli = root / "build" / executable
    if not cli.is_file():
        parser.error(f"native media verifier is missing; build it with `make media-qa-cli` ({cli})")
    return subprocess.run(
        [str(cli), "verify", "--dist-dir", str(args.dist_dir),
         "--assets-dir", str(args.assets_dir), "--expected-fps", str(args.expected_fps)],
        check=False,
    ).returncode


if __name__ == "__main__":
    raise SystemExit(main())
