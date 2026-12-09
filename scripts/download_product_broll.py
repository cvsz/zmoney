#!/usr/bin/env python3
"""Compatibility entry point for native product-gallery staging."""

import argparse
import importlib
import os
import subprocess
import sys
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from scripts.product_gallery_browser import MAX_PAGE_BYTES, fetch_rendered_html
else:
    browser_module = importlib.import_module(
        "scripts.product_gallery_browser" if __package__ else "product_gallery_browser"
    )
    MAX_PAGE_BYTES = browser_module.MAX_PAGE_BYTES
    fetch_rendered_html = browser_module.fetch_rendered_html

ROOT = Path(__file__).resolve().parent.parent


def render_html_helper(argv: list[str]) -> int:
    helper = argparse.ArgumentParser(description="Internal bounded JavaScript gallery renderer")
    helper.add_argument("--render-html", dest="url", required=True)
    helper.add_argument("--output-html", type=Path, required=True)
    args = helper.parse_args(argv)
    try:
        rendered = fetch_rendered_html(args.url)
        if len(rendered.encode("utf-8")) > MAX_PAGE_BYTES:
            raise ValueError("Rendered product page exceeds the configured size limit")
        args.output_html.write_text(rendered, encoding="utf-8")
        return 0
    except Exception as exc:  # noqa: BLE001 - browser helper errors must fail closed
        print(f"[BROLL] Browser extraction failed ({type(exc).__name__})", file=sys.stderr)
        return 1


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == "--render-html":
        return render_html_helper(sys.argv[1:])

    parser = argparse.ArgumentParser(description="Stage operator-approved product photos using the native tool.")
    parser.add_argument("--url", required=True, help="HTTPS product page URL")
    parser.add_argument("--out", type=Path, required=True, help="New destination under assets/")
    parser.add_argument("--confirm-rights", action="store_true",
                        help="Confirm permission to download and use the source images")
    parser.add_argument("--min-width", type=int, default=600)
    parser.add_argument("--min-height", type=int, default=600)
    parser.add_argument("--min-photos", type=int, default=9)
    parser.add_argument("--use-playwright", choices=("auto", "always", "never"), default="auto")
    args = parser.parse_args()
    if not args.confirm_rights:
        parser.error("--confirm-rights is required; public availability does not establish usage rights")
    executable = ROOT / "build" / ("product_media_cli.exe" if os.name == "nt" else "product_media_cli")
    if not executable.is_file():
        print("[BROLL] Native product media CLI is missing; run make product-media-cli first", file=sys.stderr)
        return 1
    command = [
        str(executable), "--url", args.url, "--out", str(args.out), "--assets-root", str(ROOT / "assets"),
        "--min-width", str(args.min_width), "--min-height", str(args.min_height),
        "--min-photos", str(args.min_photos), "--use-playwright", args.use_playwright,
        "--python", sys.executable, "--browser-helper", str(Path(__file__).resolve()), "--confirm-rights",
    ]
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
