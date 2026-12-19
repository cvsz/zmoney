"""Stripe sandbox Checkout Session creation and idempotent webhook fulfillment."""

from __future__ import annotations

import os
from typing import Any, cast
from urllib.parse import urlparse

import stripe
from fastapi import HTTPException

from app.ledger import LedgerStore
from app.pricing import CATALOG, configured_settings, quote


def _sandbox_api_key() -> str:
    if os.environ.get("APP_ENV", "development").strip().lower() == "production":
        raise HTTPException(status_code=404, detail="Sandbox checkout is disabled in production")
    if os.environ.get("STRIPE_MODE", "").strip().lower() != "sandbox":
        raise HTTPException(status_code=503, detail="STRIPE_MODE must be set to sandbox")
    if os.environ.get("STRIPE_CHECKOUT_ENABLED", "false").strip().lower() != "true":
        raise HTTPException(status_code=503, detail="Sandbox checkout is disabled; set STRIPE_CHECKOUT_ENABLED=true")
    stripe_key = os.environ.get("STRIPE_SANDBOX_API_KEY", "").strip()
    if not stripe_key.startswith(("sk_test_", "rk_test_")):
        raise HTTPException(status_code=503, detail="Valid sandbox Stripe key (sk_test_ or rk_test_) required")
    return stripe_key


def checkout_origin() -> str:
    raw = os.environ.get("STRIPE_CHECKOUT_ORIGIN", "https://pay.zeaz.dev").strip().rstrip("/")
    parsed = urlparse(raw)
    if parsed.scheme not in {"http", "https"} or not parsed.netloc or parsed.path or parsed.query:
        raise HTTPException(status_code=503, detail="STRIPE_CHECKOUT_ORIGIN must be a valid http(s) origin")
    return raw


def create_checkout_session(
    *,
    customer_id: str,
    item_id: str,
    ledger: LedgerStore,
) -> dict[str, Any]:
    """Create a one-time THB sandbox Checkout Session from the allowlisted catalog."""
    sandbox_key = _sandbox_api_key()
    origin = checkout_origin()

    item = next((entry for entry in CATALOG if entry.item_id == item_id), None)
    if item is None:
        raise HTTPException(status_code=400, detail="Unknown catalog item_id")

    item_quote = quote(item, configured_settings())
    order_id = ledger.create_order(
        customer_id=customer_id,
        item_id=item_id,
        currency=item_quote["currency"],
        subtotal_satang=item_quote["subtotal_satang"],
        vat_satang=item_quote["vat_satang"],
        total_satang=item_quote["total_satang"],
    )

    line_items: list[dict[str, Any]] = [
        {
            "price_data": {
                "currency": "thb",
                "product_data": {
                    "name": item_quote["name"],
                    "description": item_quote["description"],
                },
                "unit_amount": item_quote["subtotal_satang"],
            },
            "quantity": 1,
        }
    ]
    if item_quote["vat_satang"] > 0:
        line_items.append(
            {
                "price_data": {
                    "currency": "thb",
                    "product_data": {
                        "name": "VAT (7%)",
                        "description": f"VAT for {item_quote['name']}",
                    },
                    "unit_amount": item_quote["vat_satang"],
                },
                "quantity": 1,
            }
        )

    client = stripe.StripeClient(sandbox_key)
    session = client.v1.checkout.sessions.create(
        params=cast(
            Any,
            {
                "mode": "payment",
                "line_items": line_items,
                "client_reference_id": order_id,
                "metadata": {
                    "order_id": order_id,
                    "customer_id": customer_id,
                    "item_id": item_id,
                },
                "success_url": f"{origin}/checkout/success?order_id={order_id}&session_id={{CHECKOUT_SESSION_ID}}",
                "cancel_url": f"{origin}/checkout/cancel?order_id={order_id}",
            },
        ),
        options={"idempotency_key": f"checkout-{order_id}"},
    )
    ledger.attach_stripe_session(order_id, session.id)
    return {
        "order_id": order_id,
        "session_id": session.id,
        "checkout_url": session.url,
        "quote": item_quote,
    }


def _extract_order_id(obj: dict[str, Any], ledger: LedgerStore) -> str | None:
    metadata = obj.get("metadata") or {}
    if isinstance(metadata, dict) and isinstance(metadata.get("order_id"), str):
        return metadata["order_id"]
    client_ref = obj.get("client_reference_id")
    if isinstance(client_ref, str) and client_ref:
        return client_ref
    session_id = obj.get("id")
    if isinstance(session_id, str) and session_id.startswith("cs_"):
        order = ledger.get_order_by_session(session_id)
        if order is not None:
            return str(order["order_id"])
    pi = obj.get("payment_intent")
    if isinstance(pi, str) and pi:
        order = ledger.get_order_by_payment_intent(pi)
        if order is not None:
            return str(order["order_id"])
    return None


def handle_stripe_webhook(
    *,
    payload: bytes,
    sig_header: str | None,
    ledger: LedgerStore,
) -> dict[str, str]:
    """Verify Stripe webhook signature and apply idempotent fulfillment or reversal."""
    webhook_secret = os.environ.get("STRIPE_WEBHOOK_SECRET", "").strip()
    if not webhook_secret:
        raise HTTPException(status_code=503, detail="STRIPE_WEBHOOK_SECRET is not configured")
    if not sig_header:
        raise HTTPException(status_code=400, detail="Missing Stripe-Signature header")

    try:
        raw_event = stripe.Webhook.construct_event(payload, sig_header, webhook_secret)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail="Invalid webhook payload") from exc
    except stripe.SignatureVerificationError as exc:
        raise HTTPException(status_code=400, detail="Invalid webhook signature") from exc

    event: dict[str, Any] = raw_event.to_dict() if hasattr(raw_event, "to_dict") else dict(raw_event)

    if bool(event.get("livemode")):
        raise HTTPException(status_code=400, detail="Live-mode webhook events are rejected in sandbox mode")

    event_id = str(event["id"])
    event_type = str(event["type"])
    obj = event["data"]["object"]

    if event_type in {"checkout.session.completed", "checkout.session.async_payment_succeeded"}:
        if obj.get("payment_status") != "paid":
            return {"status": "ignored_unpaid", "event_id": event_id}
        order_id = _extract_order_id(obj, ledger)
        if not order_id:
            raise HTTPException(status_code=400, detail="Missing order_id on paid session")
        try:
            outcome = ledger.fulfill_paid_session(
                event_id=event_id,
                event_type=event_type,
                order_id=order_id,
                session_id=str(obj.get("id", "")),
                payment_intent_id=obj.get("payment_intent"),
                amount_total=int(obj.get("amount_total", -1)),
                currency=str(obj.get("currency", "")),
            )
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        return {"status": outcome, "event_id": event_id, "order_id": order_id}

    if event_type == "checkout.session.expired":
        order_id = _extract_order_id(obj, ledger)
        if order_id:
            outcome = ledger.mark_order_status(
                event_id=event_id,
                event_type=event_type,
                order_id=order_id,
                new_status="expired",
            )
            return {"status": outcome, "event_id": event_id, "order_id": order_id}
        return {"status": "ignored_unknown_order", "event_id": event_id}

    if event_type == "checkout.session.async_payment_failed":
        order_id = _extract_order_id(obj, ledger)
        if order_id:
            outcome = ledger.mark_order_status(
                event_id=event_id,
                event_type=event_type,
                order_id=order_id,
                new_status="failed",
            )
            return {"status": outcome, "event_id": event_id, "order_id": order_id}
        return {"status": "ignored_unknown_order", "event_id": event_id}

    if event_type in {"charge.refunded", "charge.dispute.created"}:
        order_id = _extract_order_id(obj, ledger)
        if order_id:
            new_status = "refunded" if event_type == "charge.refunded" else "disputed"
            outcome = ledger.mark_order_status(
                event_id=event_id,
                event_type=event_type,
                order_id=order_id,
                new_status=new_status,
                reverse_fulfillment=True,
            )
            return {"status": outcome, "event_id": event_id, "order_id": order_id}
        return {"status": "ignored_unknown_order", "event_id": event_id}

    return {"status": "ignored", "event_id": event_id}
