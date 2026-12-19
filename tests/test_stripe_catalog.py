"""Tests for the Stripe sandbox catalog preview and idempotent sync logic."""

from __future__ import annotations

import os
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from scripts.stripe_catalog import (
    ROOT_DIR,
    _test_api_key,
    catalog_preview,
    main,
    sync_catalog,
)


class Page(list):
    def auto_paging_iter(self):
        return iter(self)


class StripeCatalogTests(unittest.TestCase):
    def test_preview_is_local_and_lists_customer_prices(self) -> None:
        result = catalog_preview()
        self.assertEqual(result["api_calls"], 0)
        self.assertEqual(result["mode"], "dry_run")
        self.assertEqual(
            [item["id"] for item in result["items"]],
            ["render_once", "export_license", "points_100"],
        )
        self.assertEqual(
            [item["total_satang"] for item in result["items"]],
            [12_249, 34_582, 56_915],
        )

    def test_sync_reuses_matching_objects_and_creates_only_missing(self) -> None:
        existing_product = SimpleNamespace(
            id="prod_existing",
            metadata={"zmoney_catalog_id": "render_once"},
        )
        existing_price = SimpleNamespace(
            id="price_existing",
            active=True,
            currency="thb",
            unit_amount=11_448,
            metadata={
                "zmoney_catalog_id": "render_once",
                "zmoney_price_version": "v1",
            },
        )

        products = SimpleNamespace(
            list=Mock(return_value=Page([existing_product])),
            create=Mock(
                side_effect=lambda params, options: SimpleNamespace(
                    id=f"prod_{params['metadata']['zmoney_catalog_id']}"
                )
            ),
        )
        prices = SimpleNamespace(
            list=Mock(
                side_effect=[Page([existing_price]), Page([]), Page([])]
            ),
            create=Mock(
                side_effect=lambda params, options: SimpleNamespace(
                    id=f"price_{params['metadata']['zmoney_catalog_id']}"
                )
            ),
        )
        client = SimpleNamespace(
            v1=SimpleNamespace(products=products, prices=prices)
        )

        result = sync_catalog(client)

        self.assertEqual(products.create.call_count, 2)
        self.assertEqual(prices.create.call_count, 2)
        self.assertEqual(result["deleted_objects"], 0)
        self.assertFalse(result["items"][0]["product_created"])
        self.assertFalse(result["items"][0]["price_created"])
        self.assertTrue(result["items"][1]["product_created"])
        self.assertTrue(result["items"][1]["price_created"])
        product_keys = [
            call.kwargs["options"]["idempotency_key"]
            for call in products.create.call_args_list
        ]
        self.assertEqual(
            product_keys,
            [
                "zmoney-product-export_license-v1",
                "zmoney-product-points_100-v1",
            ],
        )

    def test_sync_does_not_reuse_unversioned_legacy_price(self) -> None:
        product = SimpleNamespace(
            id="prod_render",
            metadata={"zmoney_catalog_id": "render_once"},
        )
        legacy_price = SimpleNamespace(
            id="price_legacy", active=True, currency="thb", unit_amount=11_448,
            metadata={},
        )
        products = SimpleNamespace(list=Mock(return_value=Page([product])), create=Mock())
        prices = SimpleNamespace(
            list=Mock(side_effect=[Page([legacy_price]), Page([]), Page([])]),
            create=Mock(
                side_effect=lambda params, options: SimpleNamespace(
                    id=f"price_{params['metadata']['zmoney_catalog_id']}"
                )
            ),
        )
        client = SimpleNamespace(v1=SimpleNamespace(products=products, prices=prices))

        result = sync_catalog(client)

        self.assertNotEqual(result["items"][0]["price_id"], "price_legacy")
        self.assertTrue(result["items"][0]["price_created"])

    def test_apply_requires_sandbox_mode_and_test_key(self) -> None:
        env = {
            "APP_ENV": "development",
            "STRIPE_MODE": "sandbox",
            "STRIPE_SANDBOX_API_KEY": "sk_live_REDACTED",
        }
        with patch.dict(os.environ, env, clear=True), self.assertRaises(ValueError):
            _test_api_key()

    def test_apply_is_disabled_in_production(self) -> None:
        env = {
            "APP_ENV": "production",
            "STRIPE_MODE": "sandbox",
            "STRIPE_SANDBOX_API_KEY": "sk_test_REDACTED",
        }
        with patch.dict(os.environ, env, clear=True), self.assertRaises(ValueError):
            _test_api_key()

    def test_apply_accepts_restricted_test_key(self) -> None:
        env = {
            "APP_ENV": "development",
            "STRIPE_MODE": "sandbox",
            "STRIPE_SANDBOX_API_KEY": "rk_test_REDACTED",
        }
        with patch.dict(os.environ, env, clear=True):
            self.assertEqual(_test_api_key(), "rk_test_REDACTED")

    def test_apply_loads_dotenv_without_overriding_environment(self) -> None:
        env = {"APP_ENV": "development"}
        with (
            patch.dict(os.environ, env, clear=True),
            patch("scripts.stripe_catalog.load_dotenv") as load_dotenv,
            patch("stripe.StripeClient") as client_factory,
            patch("scripts.stripe_catalog.sync_catalog", return_value={"mode": "sandbox"}),
        ):
            def load_key(_path, override):
                self.assertFalse(override)
                os.environ["STRIPE_MODE"] = "sandbox"
                os.environ["STRIPE_SANDBOX_API_KEY"] = "sk_test_REDACTED"

            load_dotenv.side_effect = load_key
            self.assertEqual(main(["--apply"]), 0)

        load_dotenv.assert_called_once_with(ROOT_DIR / ".env", override=False)
        client_factory.assert_called_once_with("sk_test_REDACTED")


if __name__ == "__main__":
    unittest.main()
