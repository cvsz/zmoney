#!/usr/bin/env python3
"""Compatibility entry point for the native reviewed-media queue processor."""

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main() -> int:
    parser = argparse.ArgumentParser(description="Preview or render reviewed product queue jobs.")
    parser.add_argument("--queue-file", type=Path, required=True, help="JSONL file containing reviewed jobs")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="Preview jobs (the default)")
    mode.add_argument("--apply", action="store_true", help="Run render and QA; never publishes or prunes")
    args = parser.parse_args()

    executable = "queue_jobs_cli.exe" if os.name == "nt" else "queue_jobs_cli"
    cli = Path(__file__).resolve().parents[1] / "build" / executable
    if not cli.is_file():
        parser.error(f"native queue processor is missing; build it with `make cpp-build` ({cli})")
    command = [str(cli), "--root", str(ROOT), "--queue-file", str(args.queue_file), "--python", sys.executable]
    if args.apply:
        command.append("--apply")
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
