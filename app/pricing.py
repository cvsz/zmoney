"""Demo customer prices with VAT and estimated Stripe costs absorbed."""

from __future__ import annotations

import os
from dataclasses import dataclass
from typing import TypedDict

MAX_QUOTE_TOTAL_SATANG = 100_000_000


@dataclass(frozen=True)
class PricingSettings:
    vat_bps: int = 700
    stripe_fee_bps: int = 365
    stripe_fixed_fee_satang: int = 1_000
    stripe_fee_vat_bps: int = 700


@dataclass(frozen=True)
class CatalogItem:
    item_id: str
    name: str
    description: str
    target_net_satang: int


class CustomerQuote(TypedDict):
    id: str
    name: str
    description: str
    currency: str
    subtotal_satang: int
    vat_satang: int
    total_satang: int


CATALOG = (
    CatalogItem("render_once", "One video render", "One-time render credit", 9_900),
    CatalogItem("export_license", "One-time export", "One-time export entitlement", 29_900),
    CatalogItem("points_100", "100 points", "100 points; proposed render cost is 10 points", 49_900),
)


def _configured_int(name: str, default: int, minimum: int, maximum: int) -> int:
    raw = os.getenv(name)
    if raw is None or raw == "":
        return default
    try:
        value = int(raw)
    except ValueError as exc:
        raise ValueError(f"{name} must be an integer") from exc
    if not minimum <= value <= maximum:
        raise ValueError(f"{name} must be between {minimum} and {maximum}")
    return value


def configured_settings() -> PricingSettings:
    return PricingSettings(
        vat_bps=_configured_int("STRIPE_PRICE_VAT_BPS", 700, 0, 10_000),
        stripe_fee_bps=_configured_int("STRIPE_FEE_PERCENT_BPS", 365, 0, 10_000),
        stripe_fixed_fee_satang=_configured_int("STRIPE_FEE_FIXED_SATANG", 1_000, 0, 10_000_000),
        stripe_fee_vat_bps=_configured_int("STRIPE_FEE_VAT_BPS", 700, 0, 10_000),
    )


def _round_half_up_ratio(amount: int, rate_bps: int) -> int:
    return (amount * rate_bps + 5_000) // 10_000


def _calculate(subtotal_satang: int, settings: PricingSettings) -> tuple[int, int, int, int]:
    vat_satang = _round_half_up_ratio(subtotal_satang, settings.vat_bps)
    total_satang = subtotal_satang + vat_satang
    stripe_fee_satang = (
        _round_half_up_ratio(total_satang, settings.stripe_fee_bps)
        + settings.stripe_fixed_fee_satang
    )
    stripe_fee_vat_satang = _round_half_up_ratio(stripe_fee_satang, settings.stripe_fee_vat_bps)
    merchant_net_satang = total_satang - vat_satang - stripe_fee_satang - stripe_fee_vat_satang
    return vat_satang, total_satang, stripe_fee_satang, merchant_net_satang


def quote(item: CatalogItem, settings: PricingSettings) -> CustomerQuote:
    """Return the minimum tax-exclusive price that preserves the target net in satang."""
    low = 0
    high = max(item.target_net_satang, 1)
    while high <= MAX_QUOTE_TOTAL_SATANG:
        if _calculate(high, settings)[3] >= item.target_net_satang:
            break
        high *= 2
    if high > MAX_QUOTE_TOTAL_SATANG:
        raise ValueError("Configured fees exceed the demo quote limit")

    while low < high:
        middle = (low + high) // 2
        if _calculate(middle, settings)[3] >= item.target_net_satang:
            high = middle
        else:
            low = middle + 1

    vat_satang, total_satang, _fee_satang, _net_satang = _calculate(low, settings)
    return {
        "id": item.item_id,
        "name": item.name,
        "description": item.description,
        "currency": "thb",
        "subtotal_satang": low,
        "vat_satang": vat_satang,
        "total_satang": total_satang,
    }


def customer_catalog(settings: PricingSettings | None = None) -> list[CustomerQuote]:
    active_settings = settings or configured_settings()
    return [quote(item, active_settings) for item in CATALOG]
