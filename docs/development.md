# Development

## Template validation

1. Clone the repository.
2. Install Python 3 and any optional lint tools.
3. Run:

   ```bash
   make validate-template
   ```

4. Run project-specific formatting, linting, type checks, tests, build, and security checks before opening a pull request.

## Optional Thai Video Engine example

The example targets Python 3.10+, C++20, CMake 3.20+, FFmpeg, libcurl, libxml2, FreeType, HarfBuzz, ICU, and a Thai font. Install the corresponding development packages plus its Python dependencies into a virtual environment and build the renderer:

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -r scripts/requirements.txt
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

The renderer defaults to CPU decode/encode and uses system RAM for its frame and audio buffers. The CPU H.264 path keeps the configured `libx264` CRF and output resolution/FPS. GPU decode/encode is opt-in with `build/render_thai_video --hw`; use `--no-hw` to force CPU mode even when a GPU context is explicitly enabled. Hardware encoders can produce different bitstreams, so compare actual output quality before selecting them for a release.

The dashboard binds to `127.0.0.1`. Configure `ZMONEY_DASHBOARD_TOKEN` to a random value of at least 32 characters to enable generation, rendering, and media upload. Without it, mutating routes fail closed. Uploaded media is limited to 250 MiB and written to `assets/`; masters are written to `dist/`.

Before E2E rendering, provide one supported image/video visual per scene or beat and review the storyboard's `compliance_audit` fields manually. The storyboard generator creates a draft with review flags unset; it does not verify product claims or legal disclosures. Run `make e2e PYTHON=.venv/bin/python` to invoke the native C++ pipeline orchestrator. It synthesizes TTS through the explicit `edge_tts` provider boundary, renders, normalizes all master audio to `-14 LUFS` with `-1.5 dBTP` target peak, enforces measured loudness within ±1 LU and true peak at or below `-1 dBTP`, generates a visual provenance manifest, probes all expected masters, extracts contact sheets and frames, enforces per-tile/per-frame luma, and writes `dist/qa_report.json` only after all gates pass. Run `make cpp-build` before triggering rendering from the dashboard. Review frames remain in `/tmp/thai_video_frames`; `make e2e-clean` removes only generated contact sheets and `frame_*.jpg` files there.

`make e2e-publish` re-runs the same QA gates and previews both uploaders. `make e2e-publish APPLY=1` performs live uploads and requires valid platform credentials and authorization. Archive pruning remains preview-only unless `scripts/prune_old_mp4s.py --apply` is passed. TTS requires network access to the Edge TTS service. The default `e2e` target does not upload or prune.

### Reviewed media queue

Queue input is JSON Lines. Each entry references a reviewed storyboard and an isolated visual-asset directory under `assets/`; product-page scraping is intentionally not implicit. Example entry:

```json
{"job_id":"demo-001","storyboard":"storyboards/demo-001.json","assets_dir":"assets/queue/demo-001"}
```

The storyboard must set both human review fields in `compliance_audit` to `true`, set `review_required` to `false`, and provide a real visual file for every scene/beat. Native C++ validates queue JSONL, repository paths, review flags, and required visuals. Preview first with `make queue QUEUE_FILE=queue.jsonl`; `make queue QUEUE_FILE=queue.jsonl APPLY=1` runs render and QA only, writing to `dist/queue/<job_id>/`. Native C++ manages exclusive locks, atomic status files, worker dispatch, and QA-result checks; `scripts/process_url_queue.py` remains a compatibility argument wrapper. A successful job is recorded under ignored `.tmp/queue-status/` and skipped on later runs. Existing output, duplicate IDs, active/stale locks, and failed jobs are not overwritten automatically. This queue never publishes or prunes.

For product pages, first build the native tool with `make product-media-cli`, then run `scripts/download_product_broll.py --url 'https://example.com/item' --out assets/queue/demo-001 --confirm-rights`. The Python entry point delegates static extraction and staging to `build/product_media_cli`, which supports JSON-LD, OpenGraph, `srcset`, and image tags and stages up to nine unique, high-resolution images as `scene_01.jpg`–`scene_05.jpg` and `beat_01.jpg`–`beat_04.jpg`. Fetches require credential-free HTTPS to public IP addresses, do not follow redirects, and enforce response and aggregate size limits. JavaScript gallery rendering remains an optional bounded Playwright helper (`--use-playwright auto|always|never`, default `auto`); install it with `pip install playwright` and `python -m playwright install chromium`. Browser requests are intercepted and only HTTPS GETs are sent through the validated pinned-IP client; service workers and WebSockets are blocked and request/transfer budgets apply. Gallery order is not scene meaning: inspect/reorder every image and keep storyboard compliance review human-owned. It fails without writing assets when the minimum image count is not met.

`setup_thai_video_engine.sh` is a compatibility build wrapper. It does not install system packages or regenerate source files.

## Quality expectations

- Keep changes small and reviewable.
- Read `AGENTS.md` and narrower subtree instructions before editing.
- Add tests for behavior changes.
- Prefer deterministic/reproducible tooling.
- Keep CI permissions least privilege.
- Pin Actions/dependencies according to the project's supply-chain policy.
- Do not commit secrets or local credentials.
- Do not weaken security/CI gates to obtain a passing build.
- Fix the root cause of failed validation rather than excluding relevant checks.

## Pull-request validation

Before merge, capture exact-head evidence for the checks that apply to the change. Do not rely on a previously green commit after the PR head has changed.

For repository administration changes, use the read-back verifier:

```bash
python3 scripts/github_admin.py --repo OWNER/REPO --verify
```

## Documentation

Update architecture, development, release, governance, security, ADRs, and operational docs when their assumptions change.

Documentation must distinguish intended configuration from verified effective state.
