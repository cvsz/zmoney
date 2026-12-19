"""Tests for the offline, integer-satang Stripe demo price calculator."""

from __future__ import annotations

import os
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient

from app.pricing import CATALOG, PricingSettings, _calculate, customer_catalog, quote
from app.server import app


class StripePricingTests(unittest.TestCase):
    def test_demo_prices_include_vat_and_absorb_domestic_card_fee(self) -> None:
        expected = [
            (11_448, 801, 12_249, 9_900),
            (32_320, 2_262, 34_582, 29_900),
            (53_192, 3_723, 56_915, 49_900),
        ]
        settings = PricingSettings()

        for item, values in zip(CATALOG, expected, strict=True):
            with self.subTest(item=item.item_id):
                result = quote(item, settings)
                self.assertEqual(
                    (
                        result["subtotal_satang"],
                        result["vat_satang"],
                        result["total_satang"],
                    ),
                    values[:3],
                )
                self.assertGreaterEqual(_calculate(result["subtotal_satang"], settings)[3], values[3])

    def test_catalog_keeps_stripe_fee_estimate_out_of_customer_response(self) -> None:
        response = customer_catalog()
        self.assertEqual(len(response), 3)
        for item in response:
            self.assertEqual(item["currency"], "thb")
            self.assertNotIn("stripe_fee_satang", item)
            self.assertNotIn("merchant_net_satang", item)
            self.assertEqual(item["total_satang"], item["subtotal_satang"] + item["vat_satang"])

    def test_configured_fee_values_are_bounded_and_integer_only(self) -> None:
        from app.pricing import configured_settings

        for name, value in (
            ("STRIPE_FEE_PERCENT_BPS", "-1"),
            ("STRIPE_FEE_PERCENT_BPS", "10001"),
            ("STRIPE_FEE_FIXED_SATANG", "1.5"),
        ):
            with (
                self.subTest(name=name, value=value),
                patch.dict(os.environ, {name: value}),
                self.assertRaises(ValueError),
            ):
                configured_settings()

    def test_quote_rejects_fee_schedule_that_cannot_fit_cap(self) -> None:
        settings = PricingSettings(stripe_fee_bps=10_000, stripe_fee_vat_bps=10_000)
        with self.assertRaises(ValueError):
            quote(CATALOG[0], settings)

    def test_pricing_endpoint_is_demo_only_and_customer_safe(self) -> None:
        client = TestClient(app)
        with patch.dict(os.environ, {"STRIPE_PRICING_MODE": "demo"}, clear=True):
            response = client.get("/api/pricing")
        self.assertEqual(response.status_code, 200)
        payload = response.json()
        self.assertEqual(payload["mode"], "demo_estimate")
        self.assertEqual(payload["items"][0]["total_satang"], 12_249)
        self.assertNotIn("STRIPE_SANDBOX_API_KEY", response.text)

    def test_pricing_endpoint_is_disabled_by_default_in_production(self) -> None:
        client = TestClient(app)
        with patch.dict(os.environ, {"APP_ENV": "production"}, clear=True):
            response = client.get("/api/pricing")
        self.assertEqual(response.status_code, 404)


if __name__ == "__main__":
    unittest.main()
