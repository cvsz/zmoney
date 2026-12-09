#!/usr/bin/env python3
"""Normalize MP4 master audio and measure integrated loudness and true peak."""

import json
import os
import subprocess
from pathlib import Path


def parse_loudness_report(output: str) -> dict[str, float]:
    result = subprocess.run(
        [str(_audio_quality_cli()), "parse-report"], input=output, capture_output=True,
        text=True, check=False,
    )
    if result.returncode != 0:
        raise ValueError("ffmpeg did not produce finite integrated loudness and true-peak measurements")
    return json.loads(result.stdout)


def validate_loudness(metrics: dict[str, float]) -> list[str]:
    result = subprocess.run(
        [str(_audio_quality_cli()), "validate"], input=json.dumps(metrics),
        capture_output=True, text=True, check=False,
    )
    if result.returncode not in (0, 1):
        raise ValueError("native audio quality validation could not process the supplied metrics")
    return json.loads(result.stdout)["failures"]


def audio_policy() -> dict[str, float]:
    result = subprocess.run(
        [str(_audio_quality_cli()), "policy"], capture_output=True, text=True, check=False,
    )
    if result.returncode != 0:
        raise RuntimeError("native audio quality policy could not be read")
    return json.loads(result.stdout)


def _audio_quality_cli() -> Path:
    executable = "audio_quality_cli.exe" if os.name == "nt" else "audio_quality_cli"
    path = Path(__file__).resolve().parents[1] / "build" / executable
    if not path.is_file():
        raise RuntimeError(f"native audio quality CLI is missing; build it with `make audio-quality-cli` ({path})")
    return path


def _run_native(operation: str, path: Path) -> dict[str, float]:
    try:
        result = subprocess.run(
            [str(_audio_quality_cli()), operation, str(path)], capture_output=True,
            text=True, check=False,
        )
    except OSError as exc:
        raise RuntimeError("native audio quality operation could not start") from exc
    if result.returncode != 0:
        if "timed out" in result.stderr.lower():
            raise TimeoutError(f"Audio quality {operation} timed out")
        raise RuntimeError(f"Audio quality {operation} failed")
    try:
        metrics = json.loads(result.stdout)
    except json.JSONDecodeError as exc:
        raise RuntimeError("native audio quality operation returned invalid metrics") from exc
    if not isinstance(metrics, dict) or not all(
        isinstance(metrics.get(field), (int, float)) for field in ("integrated_lufs", "true_peak_dbtp")
    ):
        raise RuntimeError("native audio quality operation returned incomplete metrics")
    return {key: float(metrics[key]) for key in ("integrated_lufs", "true_peak_dbtp")}


def normalize_master_audio(path: Path) -> dict[str, float]:
    """Normalize audio through the native CLI and measure the replaced master."""
    if not path.is_file():
        raise FileNotFoundError(f"Rendered master not found: {path}")
    return _run_native("normalize", path)


def measure_master_loudness(path: Path) -> dict[str, float]:
    """Measure a master without modifying it."""
    if not path.is_file():
        raise FileNotFoundError(f"Rendered master not found: {path}")
    return _run_native("measure", path)
