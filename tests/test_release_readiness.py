#!/usr/bin/env python3
"""Tests for zmoney release readiness: QC, release manifest, and FastAPI endpoints."""
from __future__ import annotations

import sys
from pathlib import Path

from fastapi.testclient import TestClient

ROOT_DIR = Path(__file__).resolve().parent.parent
if str(ROOT_DIR) not in sys.path:
    sys.path.insert(0, str(ROOT_DIR))

from app.server import app
from scripts.qc_storyboard import inspect_storyboard
from scripts.release_manifest import build_manifest

client = TestClient(app)


def test_qc_storyboard_valid() -> None:
    payload = {
        "scenes": [
            {
                "id": "s1",
                "duration_sec": 5,
                "narration": "สวัสดีครับ",
                "overlay_text": "โปรโมชั่นพิเศษ",
            }
        ]
    }
    report = inspect_storyboard(payload)
    assert report["passed"] is True
    assert report["score"] == 100
    assert report["errors"] == 0
    assert report["scene_count"] == 1


def test_qc_storyboard_invalid_empty() -> None:
    report = inspect_storyboard({})
    assert report["passed"] is False
    assert report["errors"] >= 1


def test_release_manifest_structure() -> None:
    manifest = build_manifest()
    assert manifest["project"] == "zmoney"
    assert "git_commit" in manifest
    assert "python_version" in manifest
    assert isinstance(manifest["masters"], list)


def test_api_health_and_detailed() -> None:
    resp = client.get("/api/health")
    assert resp.status_code == 200
    assert resp.json() == {"status": "ok"}

    det = client.get("/api/health/detailed")
    assert det.status_code == 200
    body = det.json()
    assert body["status"] == "ok"
    assert "paths" in body
    assert "tools" in body


def test_api_qc_endpoint() -> None:
    resp = client.get("/api/qc")
    assert resp.status_code in (200, 404)
    if resp.status_code == 200:
        body = resp.json()
        assert "score" in body
        assert "passed" in body
