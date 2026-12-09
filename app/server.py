#!/usr/bin/env python3
"""FastAPI backend for the zmoney Thai Video Render Engine AdminLTE dashboard."""

import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

from fastapi import FastAPI, File, HTTPException, UploadFile
from fastapi.responses import FileResponse

from scripts.qc_storyboard import inspect_storyboard

ROOT_DIR = Path(__file__).resolve().parent.parent
STATIC_DIR = Path(__file__).resolve().parent / "static"
STORYBOARD_PATH = ROOT_DIR / "storyboard_th.json"
DIST_DIR = ROOT_DIR / "output"
ASSETS_DIR = ROOT_DIR / "output"
BUILD_DIR = ROOT_DIR / "build"

app = FastAPI(title="zmoney Thai Video Engine API", version="1.0.0")


@app.get("/")
def index() -> FileResponse:
    html_path = STATIC_DIR / "index.html"
    if not html_path.exists():
        raise HTTPException(status_code=404, detail="Frontend index.html not found")
    return FileResponse(html_path)


@app.get("/api/health")
def health() -> dict[str, str]:
    return {"status": "ok"}


@app.get("/api/health/detailed")
def health_detailed() -> dict:
    paths = {}
    for name, path in (("assets", ASSETS_DIR), ("dist", DIST_DIR), ("build", BUILD_DIR)):
        paths[name] = {
            "path": str(path),
            "exists": path.exists(),
            "writable": os.access(path, os.W_OK) if path.exists() else False,
        }
    tools = {
        tool: shutil.which(tool) is not None
        for tool in ("ffmpeg", "ffprobe", "edge-tts", "cmake")
    }
    return {
        "status": "ok",
        "storyboard_exists": STORYBOARD_PATH.is_file(),
        "paths": paths,
        "tools": tools,
    }


@app.get("/api/qc")
def qc_storyboard_endpoint() -> dict:
    if not STORYBOARD_PATH.exists():
        raise HTTPException(status_code=404, detail="storyboard_th.json not found")
    data = json.loads(STORYBOARD_PATH.read_text(encoding="utf-8"))
    return inspect_storyboard(data)


@app.get("/api/storyboard")
def get_storyboard() -> dict:
    if not STORYBOARD_PATH.exists():
        raise HTTPException(status_code=404, detail="storyboard_th.json not found")
    return json.loads(STORYBOARD_PATH.read_text(encoding="utf-8"))


@app.get("/api/masters")
def list_masters() -> list[dict]:
    if not DIST_DIR.exists():
        return []
    return [
        {
            "name": p.name,
            "size_bytes": p.stat().st_size,
            "mtime": p.stat().st_mtime,
        }
        for p in sorted(DIST_DIR.glob("*.mp4"))
    ]


@app.get("/api/assets")
def list_assets() -> list[dict]:
    if not ASSETS_DIR.exists():
        return []
    return [
        {
            "name": p.name,
            "size_bytes": p.stat().st_size,
        }
        for p in sorted(ASSETS_DIR.glob("*.mp3"))
    ]


@app.post("/api/render")
def trigger_render() -> dict[str, str | int]:
    pipeline = ROOT_DIR / "scripts" / "run_pipeline.py"
    if not pipeline.exists():
        raise HTTPException(status_code=404, detail="scripts/run_pipeline.py not found")
    proc = subprocess.Popen(
        [sys.executable, str(pipeline)],
        cwd=str(ROOT_DIR),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    return {"status": "started", "pid": proc.pid}


@app.post("/api/upload-broll")
async def upload_broll(file: UploadFile = File(...)) -> dict[str, str | int]:
    safe_name = Path(file.filename or "broll.mp4").name
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    dest = ASSETS_DIR / safe_name
    data = await file.read()
    dest.write_bytes(data)
    return {"status": "saved", "filename": safe_name, "size_bytes": len(data)}
