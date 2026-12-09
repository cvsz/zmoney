# Stripe Sandbox Income Plan

Date: 2026-12-09
Status: Design only; no Stripe API objects, checkout, or customer charges exist.

## Goal and boundary

Prepare a small, reviewable sandbox checkout for the Thai Video Engine example at
`pay.zeaz.dev`. This is a demo proposal, not a revenue forecast or production
commitment. Keep the reusable GitHub template generic. Never use live credentials
or create live products while implementing or verifying this plan.

## Proposed demo catalog

Prices are configurable demo values in THB. VAT is modeled as a separate 7% line
for the calculator; the tax registration and applicable treatment must be confirmed
by the business owner before any live sale.

| Offer | Demo price before VAT | Demo VAT (7%) | Customer total | Fulfillment concept |
|---|---:|---:|---:|---|
| Pay per use: one video render | ฿99.00 | ฿6.93 | ฿105.93 | One render credit after confirmed payment |
| One-time export/license | ฿299.00 | ฿20.93 | ฿319.93 | One-time export entitlement after confirmed payment |
| 100 points bundle | ฿499.00 | ฿34.93 | ฿533.93 | Add 100 ledgered points; proposed render cost 10 points |

Use integer satang throughout. The displayed total is `base + VAT`, rounded to
satang per line. Do not add a Stripe fee surcharge to the buyer. Treat processing
charges as merchant-side costs and report an estimate in internal margin analysis.

A demo fee estimate may use Thailand's currently published domestic card rate
(3.65% + ฿10) as an illustrative input only. Actual fees vary by payment method,
card origin, currency conversion, and account terms; PromptPay has a different
rate. Reconcile from the Stripe balance transaction instead of assuming an
estimate is the final fee. VAT on Stripe's service fees is a separate accounting
matter. Configure rates from the account's current pricing and tax advice.

## Checkout and fulfillment design

1. Keep an allowlisted server-side catalog; never accept amount, currency, points,
   VAT rate, or fulfillment quantity from the browser as authoritative.
2. Create a Stripe Checkout Session server-side with a stable internal order ID,
   THB line items, and a success/cancel URL under the verified payment hostname.
3. Fulfill only from a signature-verified webhook after checking event type,
   payment state, currency, amount, order association, and idempotency. A browser
   redirect or success page is not proof of payment.
4. Persist orders, webhook event IDs, and point grants in a durable database with
   unique constraints/transactions. Point spend and grant operations need an
   append-only ledger, balance reconciliation, and replay protection.
5. Bind every order and entitlement to an authenticated customer identity. The
   dashboard bearer token is operator access and cannot stand in for customer
   authentication. Add rate limits, abuse controls, audit events, refunds and
   dispute handling before enabling real sales.
6. Start with one-time Checkout only. Usage charging should consume a paid credit
   or points balance; do not create delayed metered charges until usage records,
   customer consent, limits, and reconciliation are designed. No subscription is
   currently proposed.

## `pay.zeaz.dev` setup

Stripe custom Checkout domains require account-side activation and are an account
configuration/pricing dependency. Configure the hostname in Stripe Dashboard,
complete Stripe's DNS verification instructions with the authorized DNS owner,
and verify TLS/Checkout redirects before use. This repository does not own DNS or
Cloudflare ingress and must not change either. Use Stripe's hosted Checkout and
its configured custom hostname only after account verification.

## Blockers and secret handling

- The local `STRIPE_SANDBOX_API_KEY` value fails test-key prefix validation and
  matches a live-key format. It was not used, printed, committed, or sent to any
  service. Treat it as potentially exposed and have the account owner revoke it
  and issue a restricted sandbox key. Do not put a live key under a sandbox name.
- `.env` resides on a mounted Windows filesystem whose observed mode is `777`;
  `chmod 600` does not establish private access there. Keep real credentials in a
  protected Linux filesystem or approved secret store, excluded from Git. Commit
  only obvious placeholders in `.env.example` if implementation later requires it.
- Stripe CLI `tools` plugin is installed. The planner invocation was denied because
  its current OAuth credential lacks the endpoint permission. No Stripe account
  objects were changed. Retry planning after the account owner grants the minimum
  required sandbox permissions; do not bypass the planner or switch to live mode.
- No checkout integration, customer identity, durable order store, or points ledger
  currently exists. The demo prices are proposals and do not demonstrate income.

## Delivery sequence and acceptance gates

1. Resolve sandbox credential safety and planner authorization; run the Stripe
   implementation planner against this written scope.
2. Design customer auth, order persistence, idempotent webhook processing, and
   append-only point ledger; document schema and failure/replay behavior.
3. Implement sandbox-only server routes and hosted Checkout. Add tests for catalog
   allowlisting, integer VAT arithmetic, forged amounts, duplicate/out-of-order
   webhooks, invalid signatures, unpaid sessions, refunds, and replayed fulfillment.
4. Configure sandbox webhook locally with Stripe CLI, exercise successful and
   failed cards, cancellation, duplicate event delivery, and points spending.
   Verify no live key, account, endpoint, or charge is used.
5. Configure `pay.zeaz.dev` only through the authorized account/DNS owners; verify
   domain status, TLS, redirects, webhook delivery, and customer-facing totals.
6. Before any live release, obtain explicit owner sign-off for tax registration,
   VAT presentation/invoicing, final prices, Stripe fees, refund policy, service
   terms/privacy, customer countries, security review, monitoring, and rollback.
   Replace sandbox credentials through a deliberate separate release process.

## References

- [Stripe Checkout custom domain documentation](https://docs.stripe.com/payments/checkout/custom-domains)
- [Stripe fulfillment and webhook guidance](https://docs.stripe.com/checkout/fulfillment)
- [Stripe Thailand pricing](https://stripe.com/th/payments/pricing)
- [Thai Revenue Department VAT overview](https://rd.go.th/english/6043.html)
