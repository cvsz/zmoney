#!/usr/bin/env python3
"""Check expected contact sheets and flag tiles that are too dark to review."""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path


def compute_tile_luma(
    image_path: Path,
    cols: int,
    rows: int,
    min_luma: float,
    active_tiles: int | None = None,
) -> tuple[list[tuple[int, int, float, bool]], tuple[int, int]]:
    if cols <= 0 or rows <= 0:
        raise ValueError(f"Invalid grid dimensions cols={cols}, rows={rows}")
    executable = "image_luma_cli.exe" if os.name == "nt" else "image_luma_cli"
    cli = Path(__file__).resolve().parents[1] / "build" / executable
    if not cli.is_file():
        raise RuntimeError(f"native image luma CLI is missing; build it with `make cpp-build` ({cli})")
    active_count = cols * rows if active_tiles is None else max(0, active_tiles)
    result = subprocess.run(
        [str(cli), "tile", str(image_path), str(cols), str(rows), str(min_luma), str(active_count)],
        capture_output=True, text=True, check=False,
    )
    if result.returncode != 0:
        raise ValueError("Native image luma analysis failed")
    report = json.loads(result.stdout)
    tiles = [
        (item["row"], item["column"], float(item["mean_luma"] or 0.0), item["passed"])
        for item in report["tiles"]
    ]
    return tiles, (report["width"], report["height"])


def compute_frame_luma(image_path: Path, min_luma: float) -> dict[str, object]:
    executable = "image_luma_cli.exe" if os.name == "nt" else "image_luma_cli"
    cli = Path(__file__).resolve().parents[1] / "build" / executable
    if not cli.is_file():
        raise RuntimeError(f"native image luma CLI is missing; build it with `make cpp-build` ({cli})")
    result = subprocess.run(
        [str(cli), "frame", str(image_path), str(min_luma)],
        capture_output=True, text=True, check=False,
    )
    if result.returncode != 0:
        raise ValueError("Native frame luma analysis failed")
    return json.loads(result.stdout)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Measure mean_luma per grid tile in contact_16x9.jpg and contact_9x16.jpg."
    )
    parser.add_argument(
        "--frames-dir",
        type=Path,
        default=Path("/tmp/thai_video_frames"),
        help="Directory containing contact sheets (default: /tmp/thai_video_frames)",
    )
    parser.add_argument(
        "--cols-16x9",
        type=int,
        default=3,
        help="Grid columns for contact_16x9.jpg (default: 3)",
    )
    parser.add_argument(
        "--rows-16x9",
        type=int,
        default=2,
        help="Grid rows for contact_16x9.jpg (default: 2)",
    )
    parser.add_argument(
        "--cols-9x16",
        type=int,
        default=2,
        help="Grid columns for contact_9x16.jpg (default: 2)",
    )
    parser.add_argument(
        "--rows-9x16",
        type=int,
        default=2,
        help="Grid rows for contact_9x16.jpg (default: 2)",
    )
    parser.add_argument(
        "--min-luma",
        type=float,
        default=12.0,
        help="Minimum acceptable tile mean_luma (default: 12.0)",
    )
    parser.add_argument(
        "--fail-on-low-luma",
        action="store_true",
        default=False,
        help="Exit with status 1 if any tile falls below --min-luma",
    )
    parser.add_argument("--json-out", type=Path, default=None, help="Write machine-readable contact/frame luma results")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    executable = "image_luma_cli.exe" if os.name == "nt" else "image_luma_cli"
    cli = Path(__file__).resolve().parents[1] / "build" / executable
    if not cli.is_file():
        print(f"Native image luma CLI is missing; build it with `make cpp-build` ({cli})", file=sys.stderr)
        return 2
    output = args.json_out or args.frames_dir / "luma_report.json"
    command = [
        str(cli), "qa", str(args.frames_dir), str(args.min_luma), str(output),
        "1" if args.fail_on_low_luma else "0", str(args.cols_16x9), str(args.rows_16x9),
        str(args.cols_9x16), str(args.rows_9x16),
    ]
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
