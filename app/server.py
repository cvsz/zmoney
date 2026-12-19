#!/usr/bin/env python3
"""FastAPI backend for the zmoney Thai Video Render Engine AdminLTE dashboard."""

import hmac
import html
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import NamedTemporaryFile

from fastapi import Depends, FastAPI, File, Header, HTTPException, Request, UploadFile
from fastapi.responses import FileResponse, HTMLResponse, Response
from pydantic import BaseModel, Field

from app.checkout import create_checkout_session, handle_stripe_webhook
from app.customer_auth import SlidingWindowRateLimiter, require_customer_auth
from app.ledger import LedgerStore
from app.pricing import customer_catalog
from scripts.qc_storyboard import inspect_storyboard

ROOT_DIR = Path(__file__).resolve().parent.parent
STATIC_DIR = Path(__file__).resolve().parent / "static"
STORYBOARD_PATH = ROOT_DIR / "storyboard_th.json"
DIST_DIR = ROOT_DIR / "dist"
RUNTIME_STORYBOARD_PATH = ROOT_DIR / ".tmp" / "storyboard_th.json"
ASSETS_DIR = ROOT_DIR / "assets"
BUILD_DIR = ROOT_DIR / "build"
MAX_UPLOAD_BYTES = 250 * 1024 * 1024
MAX_MULTIPART_OVERHEAD_BYTES = 1024 * 1024
ALLOWED_MEDIA = {
    ".mp4", ".mov", ".mkv", ".mp3", ".wav", ".aac", ".m4a",
    ".png", ".jpg", ".jpeg", ".webp",
}


def _active_storyboard_path() -> Path:
    return RUNTIME_STORYBOARD_PATH if RUNTIME_STORYBOARD_PATH.is_file() else STORYBOARD_PATH


def require_mutation_auth(authorization: str | None = Header(default=None)) -> None:
    expected = os.environ.get("ZMONEY_DASHBOARD_TOKEN", "")
    if len(expected) < 32:
        raise HTTPException(status_code=503, detail="Dashboard mutations are disabled; configure ZMONEY_DASHBOARD_TOKEN")
    if not authorization or not authorization.startswith("Bearer "):
        raise HTTPException(status_code=401, detail="Bearer token required")
    supplied = authorization[7:]
    if not hmac.compare_digest(supplied, expected):
        raise HTTPException(status_code=401, detail="Invalid bearer token")


def _has_supported_signature(extension: str, header: bytes) -> bool:
    if extension == ".png":
        return header.startswith(b"\x89PNG\r\n\x1a\n")
    if extension in {".jpg", ".jpeg"}:
        return header.startswith(b"\xff\xd8\xff")
    if extension == ".webp":
        return header.startswith(b"RIFF") and header[8:12] == b"WEBP"
    if extension == ".wav":
        return header.startswith(b"RIFF") and header[8:12] == b"WAVE"
    if extension == ".mp3":
        return header.startswith(b"ID3") or (len(header) >= 2 and header[0] == 0xFF and header[1] & 0xE0 == 0xE0)
    if extension == ".aac":
        return len(header) >= 2 and header[0] == 0xFF and header[1] & 0xF6 == 0xF0
    if extension == ".mkv":
        return header.startswith(b"\x1aE\xdf\xa3")
    if extension in {".mp4", ".mov", ".m4a"}:
        return b"ftyp" in header[:64]
    return False


class UploadBodyLimitMiddleware:
    """Reject oversized upload request bodies before multipart parsing buffers them."""

    def __init__(self, app, max_bytes: int) -> None:
        self.app = app
        self.max_bytes = max_bytes

    async def __call__(self, scope, receive, send) -> None:
        if scope.get("type") != "http" or scope.get("path") != "/api/upload-broll":
            await self.app(scope, receive, send)
            return

        headers = {key.lower(): value for key, value in scope.get("headers", [])}
        length = headers.get(b"content-length")
        if length is not None:
            try:
                if int(length) > self.max_bytes:
                    await self._too_large(send)
                    return
            except ValueError:
                await self._too_large(send)
                return

        received = 0
        response_started = False

        async def tracked_send(message) -> None:
            nonlocal response_started
            if message.get("type") == "http.response.start":
                response_started = True
            await send(message)

        async def bounded_receive():
            nonlocal received
            message = await receive()
            if message.get("type") == "http.request":
                received += len(message.get("body", b""))
                if received > self.max_bytes:
                    raise _UploadBodyTooLarge
            return message

        try:
            await self.app(scope, bounded_receive, tracked_send)
        except _UploadBodyTooLarge:
            if not response_started:
                await self._too_large(send)

    @staticmethod
    async def _too_large(send) -> None:
        body = b'{"detail":"Uploaded media request exceeds the size limit"}'
        await send({"type": "http.response.start", "status": 413, "headers": [(b"content-type", b"application/json"), (b"content-length", str(len(body)).encode())]})
        await send({"type": "http.response.body", "body": body})


class _UploadBodyTooLarge(Exception):
    pass


app = FastAPI(title="zmoney Thai Video Engine API", version="1.0.0")
UPLOAD_FILE = File(...)
CHECKOUT_RATE_LIMITER = SlidingWindowRateLimiter(max_requests=10, window_seconds=60)


class CheckoutSessionRequest(BaseModel):
    item_id: str = Field(min_length=1, max_length=64)


class SpendPointsRequest(BaseModel):
    points: int = Field(ge=1, le=100_000)
    reason: str = Field(default="render_spend", min_length=1, max_length=64)
app.add_middleware(
    UploadBodyLimitMiddleware,
    max_bytes=MAX_UPLOAD_BYTES + MAX_MULTIPART_OVERHEAD_BYTES,
)


@app.get("/")
def index() -> FileResponse:
    html_path = STATIC_DIR / "index.html"
    if not html_path.exists():
        raise HTTPException(status_code=404, detail="Frontend index.html not found")
    return FileResponse(html_path)


@app.get("/favicon.ico")
def favicon() -> Response:
    svg = (
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">'
        '<rect width="64" height="64" rx="12" fill="#0d6efd"/>'
        '<text x="50%" y="54%" dominant-baseline="middle" text-anchor="middle" '
        'font-family="sans-serif" font-size="36" font-weight="bold" fill="#fff">Z</text>'
        "</svg>"
    )
    return Response(content=svg, media_type="image/svg+xml")


@app.get("/api/health")
def health() -> dict[str, str]:
    return {"status": "ok"}


@app.get("/api/pricing")
def pricing_catalog() -> dict:
    mode = os.getenv("STRIPE_PRICING_MODE", "demo" if os.getenv("APP_ENV") != "production" else "disabled")
    if mode != "demo":
        raise HTTPException(status_code=404, detail="Pricing catalog not found")
    try:
        items = customer_catalog()
    except ValueError as exc:
        raise HTTPException(status_code=503, detail="Pricing configuration is invalid") from exc
    return {
        "mode": "demo_estimate",
        "currency": "thb",
        "items": items,
        "notes": [
            "Demo prices only; checkout and payment are not enabled.",
            "Estimated processing costs are included in the listed subtotal; no payment-method surcharge is added.",
            "VAT is shown separately and must be confirmed by the business owner before any sale.",
        ],
    }


@app.get("/api/health/detailed")
def health_detailed() -> dict:
    paths = {}
    for name, path in (("assets", ASSETS_DIR), ("dist", DIST_DIR), ("build", BUILD_DIR)):
        paths[name] = {
            "exists": path.exists(),
            "writable": os.access(path, os.W_OK) if path.exists() else False,
        }
    tools = {
        tool: shutil.which(tool) is not None
        for tool in ("ffmpeg", "ffprobe", "edge-tts", "cmake")
    }
    return {
        "status": "ok",
        "storyboard_exists": _active_storyboard_path().is_file(),
        "paths": paths,
        "tools": tools,
    }


@app.get("/api/qc")
def qc_storyboard_endpoint() -> dict:
    sb_path = _active_storyboard_path()
    if not sb_path.exists():
        raise HTTPException(status_code=404, detail="storyboard_th.json not found")
    data = json.loads(sb_path.read_text(encoding="utf-8"))
    return inspect_storyboard(data)


@app.get("/api/storyboard")
def get_storyboard() -> dict:
    sb_path = _active_storyboard_path()
    if not sb_path.exists():
        raise HTTPException(status_code=404, detail="storyboard_th.json not found")
    return json.loads(sb_path.read_text(encoding="utf-8"))


@app.get("/api/masters")
def list_masters() -> list[dict]:
    if not DIST_DIR.exists():
        return []
    resolved_dist = DIST_DIR.resolve()
    return [
        {
            "name": p.name,
            "size_bytes": p.stat().st_size,
            "mtime": p.stat().st_mtime,
        }
        for p in sorted(DIST_DIR.glob("*.mp4"))
        if p.is_file() and p.resolve().parent == resolved_dist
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
        for p in sorted(ASSETS_DIR.iterdir())
        if p.is_file() and p.suffix.lower() in ALLOWED_MEDIA
    ]


@app.get("/api/output/{filename}")
def serve_output_file(filename: str) -> FileResponse:
    if Path(filename).name != filename or Path(filename).suffix.lower() != ".mp4":
        raise HTTPException(status_code=404, detail="Output file not found")
    target = (DIST_DIR / filename).resolve()
    if not target.is_file() or target.parent != DIST_DIR.resolve():
        raise HTTPException(status_code=404, detail="Output file not found")
    return FileResponse(target)


@app.post("/api/generate-storyboard", dependencies=[Depends(require_mutation_auth)])
def generate_storyboard_endpoint(product_name: str = "ไมโครโฟนไร้สาย Pro Dual-Channel USB-C") -> dict[str, str | int]:
    cleaned_name = product_name.strip()
    if not cleaned_name or len(cleaned_name) > 200:
        raise HTTPException(status_code=400, detail="product_name must be between 1 and 200 characters")
    gen = ROOT_DIR / "scripts" / "generate_storyboard_th.py"
    if not gen.exists():
        raise HTTPException(status_code=404, detail="scripts/generate_storyboard_th.py not found")
    RUNTIME_STORYBOARD_PATH.parent.mkdir(parents=True, exist_ok=True)
    try:
        proc = subprocess.run(
            [
                sys.executable,
                str(gen),
                "--product-name",
                cleaned_name,
                "--output",
                str(RUNTIME_STORYBOARD_PATH),
            ],
            cwd=str(ROOT_DIR),
            capture_output=True,
            text=True,
            timeout=60,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise HTTPException(status_code=504, detail="Storyboard generation timed out") from exc
    except OSError as exc:
        raise HTTPException(status_code=503, detail="Storyboard generator could not be started") from exc
    if proc.returncode != 0:
        raise HTTPException(status_code=500, detail="Storyboard generation failed; check the local service logs")
    return {"status": "generated", "returncode": proc.returncode, "output": RUNTIME_STORYBOARD_PATH.name}


@app.post("/api/render", dependencies=[Depends(require_mutation_auth)])
def trigger_render() -> dict[str, str | int]:
    pipeline = BUILD_DIR / ("media_pipeline_cli.exe" if os.name == "nt" else "media_pipeline_cli")
    if not pipeline.exists():
        raise HTTPException(status_code=503, detail="Native media pipeline is not built; run make cpp-build")
    sb_path = _active_storyboard_path()
    try:
        proc = subprocess.Popen(
            [str(pipeline), "--storyboard", str(sb_path), "--python", sys.executable],
            cwd=str(ROOT_DIR),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
    except OSError as exc:
        raise HTTPException(status_code=503, detail="Render pipeline could not be started") from exc
    return {"status": "started", "pid": proc.pid, "storyboard": str(sb_path)}


@app.post("/api/upload-broll", dependencies=[Depends(require_mutation_auth)])
async def upload_broll(file: UploadFile = UPLOAD_FILE) -> dict[str, str | int]:
    raw_name = (file.filename or "").replace("\\", "/")
    safe_name = Path(raw_name).name
    if not safe_name or safe_name != raw_name or safe_name in {".", ".."}:
        raise HTTPException(status_code=400, detail="Invalid filename")
    extension = Path(safe_name).suffix.lower()
    if extension not in ALLOWED_MEDIA:
        raise HTTPException(status_code=415, detail="Unsupported media extension")
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    dest = ASSETS_DIR / safe_name
    if dest.exists():
        raise HTTPException(status_code=409, detail="An asset with this filename already exists")

    size = 0
    header = bytearray()
    temp_path: Path | None = None
    try:
        with NamedTemporaryFile(mode="wb", dir=ASSETS_DIR, prefix=".upload-", delete=False) as temp:
            temp_path = Path(temp.name)
            while chunk := await file.read(1024 * 1024):
                size += len(chunk)
                if size > MAX_UPLOAD_BYTES:
                    raise HTTPException(status_code=413, detail="Uploaded media exceeds the size limit")
                if len(header) < 64:
                    header.extend(chunk[: 64 - len(header)])
                temp.write(chunk)
            if size == 0 or not _has_supported_signature(extension, bytes(header)):
                raise HTTPException(status_code=415, detail="File content does not match a supported media format")
        try:
            os.link(temp_path, dest)
        except FileExistsError:
            raise HTTPException(status_code=409, detail="An asset with this filename already exists") from None
        return {"status": "saved", "filename": safe_name, "size_bytes": size}
    except OSError as exc:
        raise HTTPException(status_code=500, detail="Could not save uploaded media") from exc
    finally:
        await file.close()
        if temp_path is not None:
            temp_path.unlink(missing_ok=True)


@app.post("/api/checkout/sessions")
def checkout_session(
    body: CheckoutSessionRequest,
    customer_id: str = Depends(require_customer_auth),
) -> dict:
    CHECKOUT_RATE_LIMITER.check(customer_id)
    return create_checkout_session(
        customer_id=customer_id,
        item_id=body.item_id,
        ledger=LedgerStore(),
    )


@app.post("/api/webhooks/stripe")
async def stripe_webhook(
    request: Request,
    stripe_signature: str | None = Header(default=None, alias="Stripe-Signature"),
) -> dict[str, str]:
    payload = await request.body()
    return handle_stripe_webhook(
        payload=payload,
        sig_header=stripe_signature,
        ledger=LedgerStore(),
    )


@app.get("/api/me/entitlements")
def customer_entitlements(customer_id: str = Depends(require_customer_auth)) -> dict:
    return LedgerStore().customer_summary(customer_id)


@app.post("/api/me/points/spend")
def customer_spend_points(
    body: SpendPointsRequest,
    customer_id: str = Depends(require_customer_auth),
) -> dict[str, int | str]:
    try:
        remaining = LedgerStore().spend_points(
            customer_id=customer_id,
            points=body.points,
            reason=body.reason,
        )
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    return {"customer_id": customer_id, "spent_points": body.points, "points_balance": remaining}


@app.get("/checkout/success", response_class=HTMLResponse)
def checkout_success(order_id: str = "", session_id: str = "") -> HTMLResponse:
    safe_order = html.escape(order_id)
    safe_session = html.escape(session_id)
    body = (
        "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
        "<title>Sandbox Checkout Return</title></head><body>"
        "<h1>Sandbox Checkout Returned</h1>"
        "<p>This browser redirect is not proof of payment. Entitlements and points "
        "are granted only after signature-verified Stripe webhook fulfillment.</p>"
        f"<p>Order: <code>{safe_order}</code> | Session: <code>{safe_session}</code></p>"
        "<p><a href='/'>Return to dashboard</a> to check <code>/api/me/entitlements</code>.</p>"
        "</body></html>"
    )
    return HTMLResponse(content=body)


@app.get("/checkout/cancel", response_class=HTMLResponse)
def checkout_cancel(order_id: str = "") -> HTMLResponse:
    safe_order = html.escape(order_id)
    body = (
        "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
        "<title>Sandbox Checkout Cancelled</title></head><body>"
        "<h1>Sandbox Checkout Cancelled</h1>"
        "<p>No payment was completed from this redirect.</p>"
        f"<p>Order: <code>{safe_order}</code></p>"
        "<p><a href='/'>Return to dashboard</a></p>"
        "</body></html>"
    )
    return HTMLResponse(content=body)
