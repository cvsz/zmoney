"""Durable SQLite order store, entitlements, and append-only points ledger."""

from __future__ import annotations

import os
import sqlite3
import uuid
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_LEDGER_DB_PATH = ROOT_DIR / ".tmp" / "zmoney_ledger.db"
POINTS_BY_ITEM: dict[str, int] = {
    "points_100": 100,
}


def _utc_now() -> str:
    return datetime.now(UTC).isoformat()


def ledger_db_path() -> Path:
    raw = os.environ.get("ZMONEY_LEDGER_DB_PATH", "").strip()
    return Path(raw) if raw else DEFAULT_LEDGER_DB_PATH


class LedgerStore:
    """Transactional order, webhook idempotency, entitlement, and points ledger store."""

    def __init__(self, db_path: Path | None = None) -> None:
        self.db_path = db_path or ledger_db_path()
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        self._init_schema()

    def _connect(self) -> sqlite3.Connection:
        conn = sqlite3.connect(self.db_path, isolation_level=None)
        conn.row_factory = sqlite3.Row
        conn.execute("PRAGMA foreign_keys = ON")
        return conn

    def _init_schema(self) -> None:
        with self._connect() as conn:
            conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS orders (
                    order_id TEXT PRIMARY KEY,
                    customer_id TEXT NOT NULL,
                    item_id TEXT NOT NULL,
                    currency TEXT NOT NULL,
                    subtotal_satang INTEGER NOT NULL,
                    vat_satang INTEGER NOT NULL,
                    total_satang INTEGER NOT NULL,
                    status TEXT NOT NULL,
                    stripe_session_id TEXT UNIQUE,
                    stripe_payment_intent_id TEXT,
                    created_at TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS webhook_events (
                    event_id TEXT PRIMARY KEY,
                    event_type TEXT NOT NULL,
                    processed_at TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS entitlements (
                    entitlement_id INTEGER PRIMARY KEY AUTOINCREMENT,
                    customer_id TEXT NOT NULL,
                    order_id TEXT NOT NULL UNIQUE,
                    item_id TEXT NOT NULL,
                    status TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    FOREIGN KEY (order_id) REFERENCES orders(order_id)
                );
                CREATE TABLE IF NOT EXISTS points_ledger (
                    entry_id INTEGER PRIMARY KEY AUTOINCREMENT,
                    customer_id TEXT NOT NULL,
                    order_id TEXT,
                    delta_points INTEGER NOT NULL,
                    reason TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    UNIQUE(order_id, reason)
                );
                """
            )

    def create_order(
        self,
        *,
        customer_id: str,
        item_id: str,
        currency: str,
        subtotal_satang: int,
        vat_satang: int,
        total_satang: int,
    ) -> str:
        order_id = f"ord_{uuid.uuid4().hex}"
        now = _utc_now()
        with self._connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            conn.execute(
                """
                INSERT INTO orders (
                    order_id, customer_id, item_id, currency,
                    subtotal_satang, vat_satang, total_satang,
                    status, created_at, updated_at
                ) VALUES (?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?)
                """,
                (
                    order_id,
                    customer_id,
                    item_id,
                    currency,
                    subtotal_satang,
                    vat_satang,
                    total_satang,
                    now,
                    now,
                ),
            )
            conn.execute("COMMIT")
        return order_id

    def attach_stripe_session(self, order_id: str, session_id: str) -> None:
        with self._connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            conn.execute(
                "UPDATE orders SET stripe_session_id = ?, updated_at = ? WHERE order_id = ?",
                (session_id, _utc_now(), order_id),
            )
            conn.execute("COMMIT")

    def get_order(self, order_id: str) -> dict[str, Any] | None:
        with self._connect() as conn:
            row = conn.execute("SELECT * FROM orders WHERE order_id = ?", (order_id,)).fetchone()
            return dict(row) if row is not None else None

    def get_order_by_session(self, session_id: str) -> dict[str, Any] | None:
        with self._connect() as conn:
            row = conn.execute("SELECT * FROM orders WHERE stripe_session_id = ?", (session_id,)).fetchone()
            return dict(row) if row is not None else None

    def get_order_by_payment_intent(self, payment_intent_id: str) -> dict[str, Any] | None:
        with self._connect() as conn:
            row = conn.execute(
                "SELECT * FROM orders WHERE stripe_payment_intent_id = ?",
                (payment_intent_id,),
            ).fetchone()
            return dict(row) if row is not None else None

    def fulfill_paid_session(
        self,
        *,
        event_id: str,
        event_type: str,
        order_id: str,
        session_id: str,
        payment_intent_id: str | None,
        amount_total: int,
        currency: str,
    ) -> str:
        """Idempotently fulfill a paid Checkout Session inside a single transaction."""
        now = _utc_now()
        with self._connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            try:
                existing_evt = conn.execute(
                    "SELECT event_id FROM webhook_events WHERE event_id = ?",
                    (event_id,),
                ).fetchone()
                if existing_evt is not None:
                    conn.execute("COMMIT")
                    return "duplicate_event"

                order = conn.execute("SELECT * FROM orders WHERE order_id = ?", (order_id,)).fetchone()
                if order is None:
                    conn.execute("ROLLBACK")
                    raise ValueError(f"Unknown order_id: {order_id}")
                if order["stripe_session_id"] and order["stripe_session_id"] != session_id:
                    conn.execute("ROLLBACK")
                    raise ValueError("Session ID mismatch for order")
                if int(order["total_satang"]) != int(amount_total):
                    conn.execute("ROLLBACK")
                    raise ValueError("Amount mismatch for order")
                if str(order["currency"]).lower() != currency.lower():
                    conn.execute("ROLLBACK")
                    raise ValueError("Currency mismatch for order")

                conn.execute(
                    "INSERT INTO webhook_events (event_id, event_type, processed_at) VALUES (?, ?, ?)",
                    (event_id, event_type, now),
                )

                if order["status"] != "paid":
                    conn.execute(
                        """
                        UPDATE orders
                        SET status = 'paid',
                            stripe_session_id = COALESCE(stripe_session_id, ?),
                            stripe_payment_intent_id = COALESCE(?, stripe_payment_intent_id),
                            updated_at = ?
                        WHERE order_id = ?
                        """,
                        (session_id, payment_intent_id, now, order_id),
                    )
                    item_id = str(order["item_id"])
                    customer_id = str(order["customer_id"])
                    points = POINTS_BY_ITEM.get(item_id)
                    if points is not None:
                        conn.execute(
                            """
                            INSERT OR IGNORE INTO points_ledger (
                                customer_id, order_id, delta_points, reason, created_at
                            ) VALUES (?, ?, ?, 'purchase', ?)
                            """,
                            (customer_id, order_id, points, now),
                        )
                    else:
                        conn.execute(
                            """
                            INSERT OR IGNORE INTO entitlements (
                                customer_id, order_id, item_id, status, created_at
                            ) VALUES (?, ?, ?, 'active', ?)
                            """,
                            (customer_id, order_id, item_id, now),
                        )
                conn.execute("COMMIT")
                return "fulfilled"
            except Exception:
                if conn.in_transaction:
                    conn.execute("ROLLBACK")
                raise

    def mark_order_status(
        self,
        *,
        event_id: str,
        event_type: str,
        order_id: str,
        new_status: str,
        reverse_fulfillment: bool = False,
    ) -> str:
        """Idempotently record failed/expired/refunded/disputed order status."""
        now = _utc_now()
        with self._connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            try:
                existing_evt = conn.execute(
                    "SELECT event_id FROM webhook_events WHERE event_id = ?",
                    (event_id,),
                ).fetchone()
                if existing_evt is not None:
                    conn.execute("COMMIT")
                    return "duplicate_event"

                order = conn.execute("SELECT * FROM orders WHERE order_id = ?", (order_id,)).fetchone()
                if order is None:
                    conn.execute("ROLLBACK")
                    raise ValueError(f"Unknown order_id: {order_id}")

                conn.execute(
                    "INSERT INTO webhook_events (event_id, event_type, processed_at) VALUES (?, ?, ?)",
                    (event_id, event_type, now),
                )
                current_status = str(order["status"])
                if not reverse_fulfillment and current_status in {"paid", "refunded", "disputed"}:
                    conn.execute("COMMIT")
                    return f"ignored_after_{current_status}"
                conn.execute(
                    "UPDATE orders SET status = ?, updated_at = ? WHERE order_id = ?",
                    (new_status, now, order_id),
                )
                if reverse_fulfillment:
                    conn.execute(
                        "UPDATE entitlements SET status = 'revoked' WHERE order_id = ?",
                        (order_id,),
                    )
                    points = POINTS_BY_ITEM.get(str(order["item_id"]))
                    if points is not None:
                        conn.execute(
                            """
                            INSERT OR IGNORE INTO points_ledger (
                                customer_id, order_id, delta_points, reason, created_at
                            ) VALUES (?, ?, ?, ?, ?)
                            """,
                            (
                                str(order["customer_id"]),
                                order_id,
                                -points,
                                f"{new_status}_reversal",
                                now,
                            ),
                        )
                conn.execute("COMMIT")
                return new_status
            except Exception:
                if conn.in_transaction:
                    conn.execute("ROLLBACK")
                raise

    def points_balance(self, customer_id: str) -> int:
        with self._connect() as conn:
            row = conn.execute(
                "SELECT COALESCE(SUM(delta_points), 0) AS balance FROM points_ledger WHERE customer_id = ?",
                (customer_id,),
            ).fetchone()
            return int(row["balance"]) if row is not None else 0

    def spend_points(self, *, customer_id: str, points: int, reason: str = "spend") -> int:
        if points <= 0:
            raise ValueError("points must be positive")
        now = _utc_now()
        with self._connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            try:
                row = conn.execute(
                    "SELECT COALESCE(SUM(delta_points), 0) AS balance FROM points_ledger WHERE customer_id = ?",
                    (customer_id,),
                ).fetchone()
                balance = int(row["balance"]) if row is not None else 0
                if balance < points:
                    conn.execute("ROLLBACK")
                    raise ValueError("Insufficient points balance")
                conn.execute(
                    """
                    INSERT INTO points_ledger (customer_id, order_id, delta_points, reason, created_at)
                    VALUES (?, NULL, ?, ?, ?)
                    """,
                    (customer_id, -points, reason, now),
                )
                conn.execute("COMMIT")
                return balance - points
            except Exception:
                if conn.in_transaction:
                    conn.execute("ROLLBACK")
                raise

    def customer_summary(self, customer_id: str) -> dict[str, Any]:
        with self._connect() as conn:
            bal_row = conn.execute(
                "SELECT COALESCE(SUM(delta_points), 0) AS balance FROM points_ledger WHERE customer_id = ?",
                (customer_id,),
            ).fetchone()
            ent_rows = conn.execute(
                "SELECT entitlement_id, order_id, item_id, status, created_at FROM entitlements WHERE customer_id = ? ORDER BY entitlement_id DESC",
                (customer_id,),
            ).fetchall()
            ord_rows = conn.execute(
                "SELECT order_id, item_id, currency, subtotal_satang, vat_satang, total_satang, status, stripe_session_id, created_at FROM orders WHERE customer_id = ? ORDER BY created_at DESC",
                (customer_id,),
            ).fetchall()
        return {
            "customer_id": customer_id,
            "points_balance": int(bal_row["balance"]) if bal_row is not None else 0,
            "entitlements": [dict(r) for r in ent_rows],
            "orders": [dict(r) for r in ord_rows],
        }
