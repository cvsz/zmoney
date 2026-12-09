#!/usr/bin/env python3
"""Storyboard Quality Control (QC) validator for zmoney Thai video storyboards."""
from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_STORYBOARD = ROOT_DIR / "storyboard_th.json"


@dataclass(frozen=True)
class Finding:
    severity: str
    code: str
    message: str
    scene_id: str = ""

    def to_dict(self) -> dict[str, str]:
        return {
            "severity": self.severity,
            "code": self.code,
            "message": self.message,
            "scene_id": self.scene_id,
        }


def _extract_scenes(data: dict[str, Any]) -> list[dict[str, Any]]:
    if isinstance(data.get("scenes"), list):
        return data["scenes"]
    collected: list[dict[str, Any]] = []
    for key in ("youtube_shorts", "tiktok_shop"):
        section = data.get(key)
        if isinstance(section, dict) and isinstance(section.get("scenes"), list):
            for s in section["scenes"]:
                if isinstance(s, dict):
                    collected.append({"_section": key, **s})
    for key, list_key in (("youtube_longform", "scenes"), ("tiktok_shop_short", "beats")):
        section = data.get(key)
        items = section.get(list_key) if isinstance(section, dict) else None
        if isinstance(items, list):
            collected.extend({"_section": key, **item} for item in items if isinstance(item, dict))
    return collected


_TIME_RANGE = re.compile(r"^\s*(\d+(?::\d{1,2}){1,2}(?:\.\d+)?)\s*[-–—]\s*(\d+(?::\d{1,2}){1,2}(?:\.\d+)?)\s*$")


def _parse_time(value: str) -> float:
    parts = value.split(":")
    try:
        numbers = [float(part) for part in parts]
    except ValueError:
        return 0.0
    if len(numbers) == 2:
        return numbers[0] * 60 + numbers[1]
    if len(numbers) == 3:
        return numbers[0] * 3600 + numbers[1] * 60 + numbers[2]
    return 0.0


def _timestamp_duration(scene: dict[str, Any]) -> float:
    value = scene.get("timestamp_range") or scene.get("time_window")
    if not isinstance(value, str):
        return 0.0
    match = _TIME_RANGE.fullmatch(value)
    if not match:
        return 0.0
    start, end = (_parse_time(match.group(1)), _parse_time(match.group(2)))
    return end - start if end >= start else 0.0


def inspect_storyboard(data: dict[str, Any]) -> dict[str, Any]:
    """Validate a storyboard_th.json payload and return a structured QC report."""
    findings: list[Finding] = []
    if not isinstance(data, dict):
        return {
            "score": 0,
            "passed": False,
            "errors": 1,
            "warnings": 0,
            "scene_count": 0,
            "total_duration_seconds": 0.0,
            "findings": [Finding("error", "storyboard.invalid_type", "Storyboard root must be an object.").to_dict()],
        }
    scenes = _extract_scenes(data)
    if not scenes:
        findings.append(Finding("error", "storyboard.no_scenes", "Storyboard has no scenes list."))

    seen_ids: set[str] = set()
    total_duration = 0.0

    for idx, scene in enumerate(scenes):
        if not isinstance(scene, dict):
            findings.append(Finding("error", "scene.invalid_type", f"Scene at index {idx} is not an object."))
            continue
        section = scene.get("_section", "")
        raw_id = scene.get("id") or scene.get("scene_id") or f"scene_{idx + 1}"
        scene_id = f"{section}:{raw_id}" if section else str(raw_id)
        if scene_id in seen_ids:
            findings.append(Finding("error", "scene.duplicate_id", "Duplicate scene ID detected.", scene_id))
        seen_ids.add(scene_id)

        duration = scene.get("duration_sec") or scene.get("duration") or _timestamp_duration(scene)
        try:
            dur_val = float(duration)
        except (TypeError, ValueError):
            dur_val = 0.0
        if dur_val > 0:
            total_duration += dur_val
            if dur_val > 60:
                findings.append(Finding("warning", "scene.long_duration", f"Scene duration {dur_val}s exceeds 60s.", scene_id))
        elif not scene.get("timestamp_range"):
            findings.append(Finding("error", "scene.invalid_duration", "Scene must define duration_sec or timestamp_range.", scene_id))

        narration = str(scene.get("narration") or scene.get("voiceover") or scene.get("voiceover_text") or "").strip()
        if not narration:
            findings.append(Finding("warning", "scene.no_narration", "Scene has no narration/voiceover text.", scene_id))

        overlay = str(scene.get("overlay_text") or scene.get("text") or scene.get("section_name") or "").strip()
        if not overlay:
            findings.append(Finding("warning", "scene.no_overlay", "Scene has no overlay or section text.", scene_id))

    errors = sum(1 for f in findings if f.severity == "error")
    warnings = sum(1 for f in findings if f.severity == "warning")
    score = max(0, 100 - errors * 25 - warnings * 5)
    return {
        "score": score,
        "passed": errors == 0,
        "errors": errors,
        "warnings": warnings,
        "scene_count": len(scenes),
        "total_duration_seconds": round(total_duration, 2),
        "findings": [f.to_dict() for f in findings],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate storyboard_th.json quality.")
    parser.add_argument("path", nargs="?", default=str(DEFAULT_STORYBOARD), help="Path to storyboard JSON")
    args = parser.parse_args()

    target = Path(args.path)
    if not target.is_file():
        print(json.dumps({"passed": False, "error": f"File not found: {target}"}))
        return 1

    try:
        data = json.loads(target.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(json.dumps({"passed": False, "error": f"Invalid JSON: {exc}"}))
        return 1

    report = inspect_storyboard(data)
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
