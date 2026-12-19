"""Signed customer identity tokens and per-customer rate limiting."""

from __future__ import annotations

import base64
import hashlib
import hmac
import json
import os
import threading
import time
from collections import deque

from fastapi import Header, HTTPException

MIN_SECRET_LENGTH = 32
DEFAULT_TOKEN_TTL_SECONDS = 3600


def _customer_secret() -> bytes:
    token_key = os.environ.get("ZMONEY_CUSTOMER_TOKEN_SECRET", "")
    if len(token_key) < MIN_SECRET_LENGTH:
        raise HTTPException(
            status_code=503,
            detail="Customer authentication is disabled; configure ZMONEY_CUSTOMER_TOKEN_SECRET",
        )
    return token_key.encode("utf-8")


def _b64url_encode(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def _b64url_decode(data: str) -> bytes:
    padding = "=" * (-len(data) % 4)
    return base64.urlsafe_b64decode(data + padding)


def issue_customer_token(
    customer_id: str,
    *,
    signing_key: str | None = None,
    ttl_seconds: int = DEFAULT_TOKEN_TTL_SECONDS,
    now: int | None = None,
) -> str:
    """Issue an HMAC-SHA256 signed customer session token."""
    clean_id = customer_id.strip()
    if not clean_id or len(clean_id) > 128:
        raise ValueError("customer_id must be 1..128 characters")
    key = signing_key.encode("utf-8") if signing_key is not None else _customer_secret()
    if len(key) < MIN_SECRET_LENGTH:
        raise ValueError("ZMONEY_CUSTOMER_TOKEN_SECRET must be at least 32 characters")
    issued_at = int(time.time()) if now is None else now
    payload = json.dumps({"sub": clean_id, "iat": issued_at, "exp": issued_at + ttl_seconds}, separators=(",", ":"))
    payload_b64 = _b64url_encode(payload.encode("utf-8"))
    sig = hmac.new(key, payload_b64.encode("ascii"), hashlib.sha256).digest()
    return f"{payload_b64}.{_b64url_encode(sig)}"


def verify_customer_token(token: str, *, now: int | None = None) -> str:
    """Verify an HMAC-SHA256 customer session token and return customer_id."""
    key = _customer_secret()
    parts = token.split(".")
    if len(parts) != 2 or not parts[0] or not parts[1]:
        raise HTTPException(status_code=401, detail="Invalid customer token format")
    payload_b64, sig_b64 = parts
    expected_sig = hmac.new(key, payload_b64.encode("ascii"), hashlib.sha256).digest()
    try:
        supplied_sig = _b64url_decode(sig_b64)
    except Exception as exc:
        raise HTTPException(status_code=401, detail="Invalid customer token signature") from exc
    if not hmac.compare_digest(supplied_sig, expected_sig):
        raise HTTPException(status_code=401, detail="Invalid customer token signature")
    try:
        claims = json.loads(_b64url_decode(payload_b64).decode("utf-8"))
    except Exception as exc:
        raise HTTPException(status_code=401, detail="Invalid customer token payload") from exc
    customer_id = claims.get("sub")
    exp = claims.get("exp")
    current_ts = int(time.time()) if now is None else now
    if not isinstance(customer_id, str) or not customer_id.strip():
        raise HTTPException(status_code=401, detail="Invalid customer subject")
    if isinstance(exp, bool) or not isinstance(exp, int) or exp < current_ts:
        raise HTTPException(status_code=401, detail="Customer token expired")
    return customer_id


def require_customer_auth(authorization: str | None = Header(default=None)) -> str:
    """FastAPI dependency returning the authenticated customer_id."""
    if not authorization or not authorization.startswith("Bearer "):
        _customer_secret()
        raise HTTPException(status_code=401, detail="Customer Bearer token required")
    return verify_customer_token(authorization[7:])


class SlidingWindowRateLimiter:
    """Thread-safe per-customer sliding-window rate limiter."""

    def __init__(self, max_requests: int = 10, window_seconds: int = 60) -> None:
        self.max_requests = max_requests
        self.window_seconds = window_seconds
        self._hits: dict[str, deque[float]] = {}
        self._lock = threading.Lock()

    def check(self, key: str, *, now: float | None = None) -> None:
        ts = time.monotonic() if now is None else now
        cutoff = ts - self.window_seconds
        with self._lock:
            bucket = self._hits.setdefault(key, deque())
            while bucket and bucket[0] <= cutoff:
                bucket.popleft()
            if len(bucket) >= self.max_requests:
                raise HTTPException(status_code=429, detail="Too many checkout requests; please retry later")
            bucket.append(ts)
