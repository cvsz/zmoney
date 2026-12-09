# Implementation Report — Media Pipeline and Stripe Planning

Date: 2026-12-09
Repository: `zmoney` reusable GitHub template with optional Thai Video Engine example.

## Delivered locally

- Consolidated the media path around native C++ tools for TTS orchestration,
  pipeline sequencing, loudness/audio QA, stream and provenance checks, frame
  extraction/luma QA, reviewed queue processing, and static product-gallery
  staging. Python entry points remain compatibility wrappers; optional
  JavaScript-gallery rendering remains a separate bounded Playwright helper.
- Updated README, architecture, development, roadmap, inventory, migration/design
  records, and next-session handoff to reflect implementation boundaries and
  evidence without changing the generic-template contract.
- Added a Stripe sandbox income design with proposed pay-per-use, one-time, and
  points offers, customer VAT arithmetic, webhook/idempotency requirements,
  `pay.zeaz.dev` setup dependencies, and explicit live-release gates.

## Verification

`make ci` passed locally after the native product staging changes, including
repository validation, lint, typecheck, 93 Python tests, native compilation/CTest,
and security validation. Earlier isolated checks also passed for the product
staging CLI and its C++ fixtures. These checks do not establish real product-media
rights, gallery behavior, Windows runtime, hosted CI, deployment, or production
readiness. No real TTS, customer checkout, upload, or publish was run.

A fresh public HEAD request to `https://bot.zeaz.dev/` returned 404, and an
elevated local TCP/8000 check found no listener. This is point-in-time evidence;
Windows persistence, Cloudflare configuration read-back, and long-duration
monitoring are not established.

## Stripe status and proposed demo calculation

Stripe integration is not implemented and there is no verified income. Proposed
sandbox catalog (THB): ฿99 render + ฿6.93 VAT = ฿105.93; ฿299 one-time export +
฿20.93 VAT = ฿319.93; 100 points for ฿499 + ฿34.93 VAT = ฿533.93. Prices and the
7% VAT are demonstration assumptions requiring owner/accounting confirmation.
Stripe fees are merchant-side costs, not a buyer surcharge; the plan documents
internal estimates and reconciliation requirements.

The local `STRIPE_SANDBOX_API_KEY` failed test-key-format validation and matched a
live-key format. It was not displayed, used, committed, or transmitted. The owner
should revoke it and issue a restricted sandbox credential. The mounted Windows
filesystem reports `.env` mode 777 even after chmod, so it is not a suitable
credential store. The Stripe planner plugin is installed, but its call was denied
because the active OAuth credential lacks endpoint permission. No Stripe account
objects changed. The complete sequence and gates are in
[the sandbox income plan](docs/superpowers/plans/2026-12-09-stripe-sandbox-income.md).

## Delivery state and remaining work

The work is committed in three GPG-signed commits and pushed on
`docs/media-handoff-stripe-plan`. PR [#4](https://github.com/cvsz/zmoney/pull/4)
is open at head `a54c62e5605760e67134bfa431f75185b5189b74`. Hosted CI, CodeQL,
and dependency review passed on that exact head. Independent review and merge are
pending: GitHub reports `main` is unprotected, the repository reviewer variable is
not configured, and `policedbc` currently has read-only collaborator permission.
No deployment, DNS/Cloudflare mutation, live Stripe operation, charge, or
publication occurred.

Remaining readiness work includes rights-cleared real media and human review,
real product E2E, performance baseline, Windows runtime evidence, confirmed
credential rotation, Stripe customer authentication/order storage/points ledger,
verified tax and fee treatment, sandbox webhook/Checkout exercise, and authorized
`pay.zeaz.dev` account/DNS setup. None of these should be represented as complete.
