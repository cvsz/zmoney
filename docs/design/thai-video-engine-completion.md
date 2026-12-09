# Design: Template Boundary and Thai Video Engine Example

## Intent

Keep this repository safe to use as a generic GitHub template while making its
included Thai Video Engine example honest, locally usable, and unable to claim
visual or QA success when required media is missing. The request was prompted by
existing MP4 masters that contain captions over fallback slates instead of
product imagery.

## Initial audit evidence

- The root README and repository contract describe a reusable template.
- Thai Video Engine source, a FastAPI dashboard, generated media, and an ignored
  `zmoney-master.md` conversation export also exist in the checkout.
- Existing `dist/` masters were inspected through contact sheets. Their render
  logs report five fallback slates for the 16:9 track and four for each 9:16
  track; `assets/` contains TTS audio but no scene or beat images.
- `download_product_broll.py` downloads only a direct media URL. It does not
  retrieve gallery images or provide product photography.
- The initial dashboard implementation lacked mutation authentication and upload
  bounds and mixed uploaded and rendered files. Those paths have since been
  hardened; the current authorization and file constraints are described in
  `docs/development.md`.
- Cloudflare ownership documentation reserves public DNS and shared tunnel
  routes for a designated infrastructure repository. This repository has no
  Kubernetes or Cloudflare deployment tree.

## Goals

1. Preserve the generic template contract and keep template governance separate
   from optional application behavior.
2. Support operator-confirmed static product-gallery image staging with HTTPS,
   public-host, response-size, and output-path limits. Require human review and
   rights clearance; public availability does not establish usage rights.
3. Prevent rendering and release QA from treating fallback slates or missing
   imagery as proof that product visuals are present. Synthetic fallback art, if
   retained, must be identified as synthetic and must not imply it depicts the
   actual product.
4. Provide a repeatable local E2E path that normalizes and checks audio at
   `-14 LUFS` / `-1 dBTP`, checks video, extracts contact sheets and review
   frames, gates luma, and writes a machine-readable QA report. Live publishing
   and destructive archive pruning remain separate explicit actions.
5. Secure the local dashboard's state-changing endpoints, bound and validate
   uploads, keep uploaded assets separate from rendered output, and render
   user-controlled content safely in the browser.
6. Correct repository documentation and stale readiness claims using evidence
   from the current checkout.
7. Process only reviewed JSONL queue jobs with isolated source/output paths,
   per-job locks/status, and no implicit upload or pruning.

## Non-goals

- Do not make this generic template own Cloudflare DNS, shared tunnel ingress,
  Kubernetes clusters, secrets, or production deployment.
- Do not publish videos, change provider settings, delete archive data, or use
  credentials as part of local implementation or verification.
- Do not mark template checklists complete merely because a sample application
  can run locally.
- Do not treat an LLM-generated compliance boolean or a minimum-luma threshold
  as proof of legal compliance or genuine product imagery.

## Approaches considered

1. **Keep the template and document the app as an optional example (selected).**
   Preserve root governance and portability, harden and complete the existing
   example's local media flow, and update only documents whose claims change.
   This follows `AGENTS.md` and retains the work already in the checkout.
2. **Turn the repository into a product-specific video application.** Replace
   template policies and docs with deployment-specific application guidance.
   This conflicts with the repository contract and would require a separately
   authorized infrastructure owner and real deployment inputs.
3. **Remove or split the application now.** Move the app into another repository
   and leave only the template. This would discard the requested local workflow
   or require a broad repository migration, so it is not the current choice.

## Implementation boundary

The implementation hardens the existing media path and dashboard, then connects
audio normalization, stream/provenance verification, frame/contact luma checks,
and the report before any publisher can run. Static image fetching pins each
validated public DNS address for its HTTPS connection and does not follow
redirects. An optional Playwright fallback handles JavaScript-rendered galleries:
it blocks service workers and WebSockets, aborts non-HTTPS/non-GET requests, and
routes HTTPS GETs through the same public-IP-pinned client with request and
transfer budgets. Unit tests cover the request boundary; browser installation
and successful extraction from a real JavaScript gallery remain unverified.
Use `--use-playwright never` to disable it, `auto` to attempt it only after
static extraction falls short, or `always` to require it.
Any platform API behavior that depends on current provider rules must be checked
against official documentation before implementation. Platform uploads remain
dry-run unless separately authorized and configured. External infrastructure
requests are handoffs to the designated owner, not implemented here.

## Acceptance evidence

- A rendered master cannot pass the visual gate when scene/beat imagery is
  missing or only fallback slates were rendered.
- The local E2E flow fails on missing masters, failed media probes, or low-luma
  frame/tile checks and does not publish or prune by default.
- Dashboard state-changing endpoints enforce a documented local authorization
  boundary; upload type, size, filename, and destination are constrained.
- Documentation distinguishes template validation, application verification,
  publishing, deployment, and production readiness.
- Existing user changes in `app/server.py`, `app/static/index.html`,
  `tests/test_video_pipeline.py`, and `tests/test_server.py` are preserved and
  reviewed before any overlapping edits.


## Current implementation status (2026-12-09)

The native C++ path now includes TTS job orchestration, media pipeline sequencing,
audio QA, stream/provenance validation, frame extraction, luma QA, reviewed queue
processing, and static product-gallery staging. Python entry points delegate to
native tools; a separate Playwright helper remains for optional JavaScript gallery
rendering. `make ci` passed locally with 93 Python tests, native build/CTest, lint,
typecheck, validation, and security checks. This does not verify a rights-cleared
real gallery, real product render, live TTS/provider behavior, performance baseline,
Windows runtime, hosted CI, deployment, or production readiness.

Stripe is not integrated. A sandbox-only income design and its blocked credentials
are recorded in `docs/superpowers/plans/2026-12-09-stripe-sandbox-income.md`.
