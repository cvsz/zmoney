#!/usr/bin/env python3
"""Preview or idempotently create the demo catalog in Stripe test mode."""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Any

from dotenv import load_dotenv

# Keep direct execution (`python scripts/stripe_catalog.py`) equivalent to
# module execution from the repository root.
ROOT_DIR = Path(__file__).resolve().parent.parent
if str(ROOT_DIR) not in sys.path:
    sys.path.insert(0, str(ROOT_DIR))

from app.pricing import customer_catalog

CATALOG_METADATA_KEY = "zmoney_catalog_id"
PRICE_VERSION_METADATA_KEY = "zmoney_price_version"
PRICE_VERSION = "v1"


def catalog_preview() -> dict[str, Any]:
    return {
        "mode": "dry_run",
        "currency": "thb",
        "api_calls": 0,
        "items": customer_catalog(),
        "note": "Dry run only. Use --apply with a valid restricted Stripe test key to create missing objects.",
    }


def _test_api_key() -> str:
    if os.getenv("APP_ENV", "development").lower() == "production":
        raise ValueError("Catalog writes are disabled in production")
    if os.getenv("STRIPE_MODE") != "sandbox":
        raise ValueError("Set STRIPE_MODE=sandbox before catalog writes")
    key = os.getenv("STRIPE_SANDBOX_API_KEY", "")
    if not key.startswith(("sk_test_", "rk_test_")):
        raise ValueError("STRIPE_SANDBOX_API_KEY must be a Stripe test-mode key")
    return key


def _all_pages(page: Any):
    return page.auto_paging_iter()


def _metadata_value(metadata: Any, key: str) -> str | None:
    """Read a StripeObject mapping without assuming it is a plain dict."""
    if metadata is None:
        return None
    try:
        value = metadata[key]
        return str(value) if value else None
    except (KeyError, TypeError):
        return None


def sync_catalog(client: Any) -> dict[str, Any]:
    """Create missing Products and Prices; never delete or deactivate objects."""
    products = list(
        _all_pages(client.v1.products.list(params={"limit": 100}))
    )
    by_catalog_id: dict[str, Any] = {}
    for product in products:
        metadata = getattr(product, "metadata", None)
        catalog_id = _metadata_value(metadata, CATALOG_METADATA_KEY)
        if catalog_id and catalog_id not in by_catalog_id:
            by_catalog_id[catalog_id] = product

    result_items: list[dict[str, Any]] = []
    for item in customer_catalog():
        catalog_id = str(item["id"])
        product = by_catalog_id.get(catalog_id)
        product_created = product is None
        if product is None:
            product = client.v1.products.create(
                params={
                    "name": item["name"],
                    "description": item["description"],
                    "metadata": {CATALOG_METADATA_KEY: catalog_id},
                },
                options={"idempotency_key": f"zmoney-product-{catalog_id}-v1"},
            )

        prices = list(
            _all_pages(
                client.v1.prices.list(
                    params={"product": product.id, "limit": 100}
                )
            )
        )
        amount = int(item["subtotal_satang"])
        matching_price = next(
            (
                price
                for price in prices
                if getattr(price, "active", False)
                and getattr(price, "currency", "").lower() == "thb"
                and getattr(price, "unit_amount", None) == amount
                and _metadata_value(
                    getattr(price, "metadata", None), CATALOG_METADATA_KEY
                ) == catalog_id
                and _metadata_value(
                    getattr(price, "metadata", None), PRICE_VERSION_METADATA_KEY
                ) == PRICE_VERSION
            ),
            None,
        )
        price_created = matching_price is None
        if matching_price is None:
            matching_price = client.v1.prices.create(
                params={
                    "product": product.id,
                    "currency": "thb",
                    "unit_amount": amount,
                    "metadata": {
                        CATALOG_METADATA_KEY: catalog_id,
                        PRICE_VERSION_METADATA_KEY: PRICE_VERSION,
                    },
                },
                options={"idempotency_key": f"zmoney-price-{catalog_id}-{amount}-v1"},
            )

        result_items.append(
            {
                "catalog_id": catalog_id,
                "product_id": product.id,
                "product_created": product_created,
                "price_id": matching_price.id,
                "price_created": price_created,
                "currency": "thb",
                "subtotal_satang": amount,
                "vat_satang": int(item["vat_satang"]),
                "customer_total_satang": int(item["total_satang"]),
            }
        )

    return {"mode": "sandbox", "items": result_items, "deleted_objects": 0}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--apply",
        action="store_true",
        help="create missing Products and Prices using a Stripe test-mode key",
    )
    args = parser.parse_args(argv)

    try:
        if not args.apply:
            result = catalog_preview()
        else:
            load_dotenv(ROOT_DIR / ".env", override=False)
            key = _test_api_key()
            from stripe import StripeClient

            result = sync_catalog(StripeClient(key))
    except (ValueError, ImportError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    print(json.dumps(result, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
