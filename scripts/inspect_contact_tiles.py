#!/usr/bin/env python3
"""Inspect ITU-R BT.601 mean luma per grid tile across contact sheets."""

import argparse
import sys
from pathlib import Path
import numpy as np
from PIL import Image


def compute_tile_luma(
    image_path: Path,
    cols: int,
    rows: int,
    min_luma: float,
) -> tuple[list[tuple[int, int, float, bool]], tuple[int, int]]:
    if cols <= 0 or rows <= 0:
        raise ValueError(f"Invalid grid dimensions cols={cols}, rows={rows}")

    with Image.open(image_path) as im:
        rgb = np.asarray(im.convert("RGB"), dtype=np.float32)

    height, width, _ = rgb.shape
    luma = 0.299 * rgb[:, :, 0] + 0.587 * rgb[:, :, 1] + 0.114 * rgb[:, :, 2]
    tile_h = height // rows
    tile_w = width // cols

    results: list[tuple[int, int, float, bool]] = []
    for r in range(rows):
        for c in range(cols):
            y0, y1 = r * tile_h, (r + 1) * tile_h
            x0, x1 = c * tile_w, (c + 1) * tile_w
            patch = luma[y0:y1, x0:x1]
            mean_val = float(patch.mean())
            passed = mean_val >= min_luma
            results.append((r, c, mean_val, passed))

    return results, (width, height)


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
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    targets = [
        ("contact_16x9.jpg", args.cols_16x9, args.rows_16x9),
        ("contact_9x16.jpg", args.cols_9x16, args.rows_9x16),
    ]

    low_tiles: list[str] = []
    inspected_sheets = 0

    for filename, cols, rows in targets:
        path = args.frames_dir / filename
        if not path.exists():
            print(f"[SKIP] Missing contact sheet: {path}")
            continue

        inspected_sheets += 1
        tiles, (width, height) = compute_tile_luma(path, cols, rows, args.min_luma)
        print(f"=== {filename} ({width}x{height}, grid={cols}x{rows}, min_luma={args.min_luma:.2f}) ===")
        for r, c, mean_val, passed in tiles:
            tag = "OK" if passed else "LOW-LUMA / DARK"
            print(f"  tile(row={r}, col={c}) mean_luma={mean_val:6.2f}  [{tag}]")
            if not passed:
                low_tiles.append(f"{filename}[r={r},c={c}]={mean_val:.2f}")

    if inspected_sheets == 0:
        print(f"[WARN] No contact sheets found in {args.frames_dir}", file=sys.stderr)

    if low_tiles:
        msg = f"[TILE-LUMA] Low-luma tiles detected (< {args.min_luma:.2f}): " + ", ".join(low_tiles)
        print(msg, file=sys.stderr)
        if args.fail_on_low_luma:
            return 1

    print("[TILE-LUMA] Passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
