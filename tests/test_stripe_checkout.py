"""Tests for customer auth, durable ledger, sandbox Checkout, and webhook fulfillment."""

from __future__ import annotations

import hashlib
import hmac
import json
import time
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

import pytest
import stripe
from fastapi.testclient import TestClient

from app.checkout import checkout_origin
from app.customer_auth import SlidingWindowRateLimiter, issue_customer_token
from app.ledger import LedgerStore
from app.server import app

TEST_CUSTOMER_SECRET = "test-customer-secret-at-least-32-chars!"
TEST_WEBHOOK_SECRET = "whsec_test_secret_value_1234567890"


@pytest.fixture()
def isolated_env(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    db_path = tmp_path / "ledger.db"
    monkeypatch.setenv("ZMONEY_LEDGER_DB_PATH", str(db_path))
    monkeypatch.setenv("ZMONEY_CUSTOMER_TOKEN_SECRET", TEST_CUSTOMER_SECRET)
    monkeypatch.setenv("APP_ENV", "development")
    monkeypatch.setenv("STRIPE_MODE", "sandbox")
    monkeypatch.setenv("STRIPE_CHECKOUT_ENABLED", "true")
    monkeypatch.setenv("STRIPE_CHECKOUT_ORIGIN", "https://pay.zeaz.dev")
    monkeypatch.setenv("STRIPE_SANDBOX_API_KEY", "sk_test_sandbox_mock_1234567890")
    monkeypatch.setenv("STRIPE_WEBHOOK_SECRET", TEST_WEBHOOK_SECRET)
    return db_path


def _auth_header(customer_id: str = "cust_alice") -> dict[str, str]:
    token = issue_customer_token(customer_id, signing_key=TEST_CUSTOMER_SECRET)
    return {"Authorization": f"Bearer {token}"}


def test_customer_auth_fail_closed(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("ZMONEY_LEDGER_DB_PATH", str(tmp_path / "ledger.db"))
    monkeypatch.delenv("ZMONEY_CUSTOMER_TOKEN_SECRET", raising=False)
    client = TestClient(app)

    res = client.get("/api/me/entitlements")
    assert res.status_code == 503

    monkeypatch.setenv("ZMONEY_CUSTOMER_TOKEN_SECRET", TEST_CUSTOMER_SECRET)
    assert client.get("/api/me/entitlements").status_code == 401
    assert client.get("/api/me/entitlements", headers={"Authorization": "Bearer bad.token"}).status_code == 401

    expired = issue_customer_token(
        "cust_alice",
        signing_key=TEST_CUSTOMER_SECRET,
        ttl_seconds=-10,
        now=int(time.time()) - 100,
    )
    assert client.get("/api/me/entitlements", headers={"Authorization": f"Bearer {expired}"}).status_code == 401


def test_rate_limiter_enforces_limit() -> None:
    limiter = SlidingWindowRateLimiter(max_requests=2, window_seconds=60)
    limiter.check("cust_1", now=100.0)
    limiter.check("cust_1", now=101.0)
    with pytest.raises(Exception) as exc_info:
        limiter.check("cust_1", now=102.0)
    assert getattr(exc_info.value, "status_code", None) == 429
    limiter.check("cust_1", now=161.0)


def test_checkout_session_fail_closed_and_creation(isolated_env: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    client = TestClient(app)
    headers = _auth_header("cust_checkout")

    monkeypatch.setenv("APP_ENV", "production")
    assert client.post("/api/checkout/sessions", json={"item_id": "points_100"}, headers=headers).status_code == 404

    monkeypatch.setenv("APP_ENV", "development")
    monkeypatch.setenv("STRIPE_SANDBOX_API_KEY", "sk_live_forbidden")
    assert client.post("/api/checkout/sessions", json={"item_id": "points_100"}, headers=headers).status_code == 503

    monkeypatch.setenv("STRIPE_SANDBOX_API_KEY", "sk_test_sandbox_mock_1234567890")
    assert client.post("/api/checkout/sessions", json={"item_id": "unknown_item"}, headers=headers).status_code == 400

    mock_session = SimpleNamespace(id="cs_test_123", url="https://checkout.stripe.com/c/pay/cs_test_123")
    mock_client_instance = MagicMock()
    mock_client_instance.v1.checkout.sessions.create.return_value = mock_session

    with patch("app.checkout.stripe.StripeClient", return_value=mock_client_instance) as client_cls:
        res = client.post("/api/checkout/sessions", json={"item_id": "points_100"}, headers=headers)

    assert res.status_code == 200
    body = res.json()
    assert body["session_id"] == "cs_test_123"
    assert body["quote"]["currency"] == "thb"
    assert body["quote"]["total_satang"] == 56_915
    client_cls.assert_called_once_with("sk_test_sandbox_mock_1234567890")
    call_kwargs = mock_client_instance.v1.checkout.sessions.create.call_args.kwargs
    assert call_kwargs["params"]["mode"] == "payment"
    assert call_kwargs["options"]["idempotency_key"] == f"checkout-{body['order_id']}"

    order = LedgerStore(isolated_env).get_order(body["order_id"])
    assert order is not None
    assert order["status"] == "pending"
    assert order["stripe_session_id"] == "cs_test_123"


def test_webhook_fulfillment_replay_refund_and_spend(isolated_env: Path) -> None:
    client = TestClient(app)
    ledger = LedgerStore(isolated_env)
    order_id = ledger.create_order(
        customer_id="cust_points",
        item_id="points_100",
        currency="thb",
        subtotal_satang=53_192,
        vat_satang=3_723,
        total_satang=56_915,
    )
    ledger.attach_stripe_session(order_id, "cs_test_pts")

    paid_event = {
        "id": "evt_paid_1",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {
            "object": {
                "id": "cs_test_pts",
                "payment_status": "paid",
                "payment_intent": "pi_test_pts",
                "amount_total": 56_915,
                "currency": "thb",
                "metadata": {"order_id": order_id},
            }
        },
    }

    with patch("app.checkout.stripe.Webhook.construct_event", return_value=paid_event):
        res1 = client.post(
            "/api/webhooks/stripe",
            content=json.dumps(paid_event),
            headers={"Stripe-Signature": "t=1,v1=sig"},
        )
        res2 = client.post(
            "/api/webhooks/stripe",
            content=json.dumps(paid_event),
            headers={"Stripe-Signature": "t=1,v1=sig"},
        )

    assert res1.status_code == 200
    assert res1.json()["status"] == "fulfilled"
    assert res2.status_code == 200
    assert res2.json()["status"] == "duplicate_event"
    assert ledger.points_balance("cust_points") == 100

    headers = _auth_header("cust_points")
    spend_res = client.post("/api/me/points/spend", json={"points": 10, "reason": "render_1"}, headers=headers)
    assert spend_res.status_code == 200
    assert spend_res.json()["points_balance"] == 90

    bad_spend = client.post("/api/me/points/spend", json={"points": 500}, headers=headers)
    assert bad_spend.status_code == 400

    refund_event = {
        "id": "evt_refund_1",
        "type": "charge.refunded",
        "livemode": False,
        "data": {
            "object": {
                "id": "ch_test_pts",
                "payment_intent": "pi_test_pts",
            }
        },
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=refund_event):
        res_refund = client.post(
            "/api/webhooks/stripe",
            content=json.dumps(refund_event),
            headers={"Stripe-Signature": "t=1,v1=sig"},
        )
    assert res_refund.status_code == 200
    assert res_refund.json()["status"] == "refunded"
    assert ledger.points_balance("cust_points") == -10


def test_webhook_rejects_amount_mismatch_and_handles_entitlement(isolated_env: Path) -> None:
    client = TestClient(app)
    ledger = LedgerStore(isolated_env)
    order_id = ledger.create_order(
        customer_id="cust_ent",
        item_id="render_once",
        currency="thb",
        subtotal_satang=11_448,
        vat_satang=801,
        total_satang=12_249,
    )
    ledger.attach_stripe_session(order_id, "cs_test_ent")

    tampered_event = {
        "id": "evt_tampered",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {
            "object": {
                "id": "cs_test_ent",
                "payment_status": "paid",
                "payment_intent": "pi_test_ent",
                "amount_total": 100,
                "currency": "thb",
                "metadata": {"order_id": order_id},
            }
        },
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=tampered_event):
        res = client.post(
            "/api/webhooks/stripe",
            content=json.dumps(tampered_event),
            headers={"Stripe-Signature": "t=1,v1=sig"},
        )
    assert res.status_code == 400
    pending_order = ledger.get_order(order_id)
    assert pending_order is not None
    assert pending_order["status"] == "pending"

    valid_event = {
        "id": "evt_ent_ok",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {
            "object": {
                "id": "cs_test_ent",
                "payment_status": "paid",
                "payment_intent": "pi_test_ent",
                "amount_total": 12_249,
                "currency": "thb",
                "metadata": {"order_id": order_id},
            }
        },
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=valid_event):
        res_ok = client.post(
            "/api/webhooks/stripe",
            content=json.dumps(valid_event),
            headers={"Stripe-Signature": "t=1,v1=sig"},
        )
    assert res_ok.status_code == 200
    summary = client.get("/api/me/entitlements", headers=_auth_header("cust_ent")).json()
    assert len(summary["entitlements"]) == 1
    assert summary["entitlements"][0]["status"] == "active"


def test_checkout_origin_validation(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("STRIPE_CHECKOUT_ORIGIN", "https://pay.zeaz.dev")
    assert checkout_origin() == "https://pay.zeaz.dev"

    for invalid in ("ftp://pay.zeaz.dev", "https://pay.zeaz.dev/path", "https://pay.zeaz.dev?q=1"):
        monkeypatch.setenv("STRIPE_CHECKOUT_ORIGIN", invalid)
        with pytest.raises(Exception) as exc_info:
            checkout_origin()
        assert getattr(exc_info.value, "status_code", None) == 503


def test_webhook_security_unpaid_currency_expired_failed_and_dispute(
    isolated_env: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    client = TestClient(app)
    ledger = LedgerStore(isolated_env)

    monkeypatch.delenv("STRIPE_WEBHOOK_SECRET", raising=False)
    assert client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"}).status_code == 503

    monkeypatch.setenv("STRIPE_WEBHOOK_SECRET", TEST_WEBHOOK_SECRET)
    assert client.post("/api/webhooks/stripe", content=b"{}").status_code == 400

    with patch(
        "app.checkout.stripe.Webhook.construct_event",
        side_effect=stripe.SignatureVerificationError("bad sig", "t=1,v1=bad"),
    ):
        assert client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=bad"}).status_code == 400

    live_event = {"id": "evt_live", "type": "checkout.session.completed", "livemode": True, "data": {"object": {}}}
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=live_event):
        assert client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"}).status_code == 400

    unpaid_event = {
        "id": "evt_unpaid",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {"object": {"id": "cs_unpaid", "payment_status": "unpaid"}},
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=unpaid_event):
        res_unpaid = client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"})
    assert res_unpaid.status_code == 200
    assert res_unpaid.json()["status"] == "ignored_unpaid"

    exp_order = ledger.create_order(
        customer_id="cust_exp",
        item_id="export_license",
        currency="thb",
        subtotal_satang=32_320,
        vat_satang=2_262,
        total_satang=34_582,
    )
    expired_event = {
        "id": "evt_exp",
        "type": "checkout.session.expired",
        "livemode": False,
        "data": {"object": {"id": "cs_exp", "metadata": {"order_id": exp_order}}},
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=expired_event):
        res_exp = client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"})
    assert res_exp.status_code == 200
    assert res_exp.json()["status"] == "expired"

    paid_order = ledger.create_order(
        customer_id="cust_disp",
        item_id="export_license",
        currency="thb",
        subtotal_satang=32_320,
        vat_satang=2_262,
        total_satang=34_582,
    )
    ledger.attach_stripe_session(paid_order, "cs_test_disp")

    bad_currency_event = {
        "id": "evt_bad_ccy",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {
            "object": {
                "id": "cs_test_disp",
                "payment_status": "paid",
                "payment_intent": "pi_test_disp",
                "amount_total": 34_582,
                "currency": "usd",
                "metadata": {"order_id": paid_order},
            }
        },
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=bad_currency_event):
        assert client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"}).status_code == 400

    paid_event = {
        "id": "evt_disp_paid",
        "type": "checkout.session.completed",
        "livemode": False,
        "data": {
            "object": {
                "id": "cs_test_disp",
                "payment_status": "paid",
                "payment_intent": "pi_test_disp",
                "amount_total": 34_582,
                "currency": "thb",
                "metadata": {"order_id": paid_order},
            }
        },
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=paid_event):
        assert client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"}).status_code == 200

    late_failed_event = {
        "id": "evt_late_fail",
        "type": "checkout.session.async_payment_failed",
        "livemode": False,
        "data": {"object": {"id": "cs_test_disp", "metadata": {"order_id": paid_order}}},
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=late_failed_event):
        res_late = client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"})
    assert res_late.status_code == 200
    assert res_late.json()["status"] == "ignored_after_paid"
    order_after_late = ledger.get_order(paid_order)
    assert order_after_late is not None
    assert order_after_late["status"] == "paid"

    dispute_event = {
        "id": "evt_dispute",
        "type": "charge.dispute.created",
        "livemode": False,
        "data": {"object": {"id": "dp_1", "payment_intent": "pi_test_disp"}},
    }
    with patch("app.checkout.stripe.Webhook.construct_event", return_value=dispute_event):
        res_disp = client.post("/api/webhooks/stripe", content=b"{}", headers={"Stripe-Signature": "t=1,v1=sig"})
    assert res_disp.status_code == 200
    assert res_disp.json()["status"] == "disputed"
    summary = client.get("/api/me/entitlements", headers=_auth_header("cust_disp")).json()
    assert summary["entitlements"][0]["status"] == "revoked"


def test_checkout_redirect_pages_escape_and_do_not_grant_entitlement(isolated_env: Path) -> None:
    client = TestClient(app)
    res_ok = client.get("/checkout/success?order_id=ord_<script>&session_id=cs_123")
    assert res_ok.status_code == 200
    assert "not proof of payment" in res_ok.text
    assert "ord_&lt;script&gt;" in res_ok.text
    assert "<script>" not in res_ok.text

    res_cancel = client.get("/checkout/cancel?order_id=ord_cancel_<img src=x>")
    assert res_cancel.status_code == 200
    assert "Cancelled" in res_cancel.text
    assert "ord_cancel_&lt;img" in res_cancel.text


def test_real_stripe_construct_event_with_signed_payload(isolated_env: Path) -> None:
    """Exercise real stripe.Webhook.construct_event returning a Stripe Event object."""
    client = TestClient(app)
    ledger = LedgerStore(isolated_env)
    order_id = ledger.create_order(
        customer_id="cust_real_sig",
        item_id="render_once",
        currency="thb",
        subtotal_satang=11_448,
        vat_satang=801,
        total_satang=12_249,
    )
    ledger.attach_stripe_session(order_id, "cs_test_real_sig")

    payload = json.dumps(
        {
            "id": "evt_real_sig_1",
            "object": "event",
            "type": "checkout.session.completed",
            "livemode": False,
            "data": {
                "object": {
                    "id": "cs_test_real_sig",
                    "object": "checkout.session",
                    "payment_status": "paid",
                    "payment_intent": "pi_test_real_sig",
                    "amount_total": 12_249,
                    "currency": "thb",
                    "metadata": {"order_id": order_id},
                }
            },
        }
    )
    ts = int(time.time())
    sig = hmac.new(
        TEST_WEBHOOK_SECRET.encode("utf-8"),
        f"{ts}.{payload}".encode(),
        hashlib.sha256,
    ).hexdigest()

    res = client.post(
        "/api/webhooks/stripe",
        content=payload,
        headers={"Stripe-Signature": f"t={ts},v1={sig}"},
    )
    assert res.status_code == 200
    assert res.json()["status"] == "fulfilled"
    order = ledger.get_order(order_id)
    assert order is not None
    assert order["status"] == "paid"
