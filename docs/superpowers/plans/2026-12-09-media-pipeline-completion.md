# Media Pipeline Completion Implementation Record

**Outcome:** Local render and QA path implemented. Real product assets and human review remain operator inputs.

## C++ media-pipeline migration (user-directed follow-up)

The user confirmed that the migration scope is the renderer and media pipeline,
not the reusable GitHub-template tooling or dashboard. The existing encoder in
`src/main.cpp` is already C++20 and uses FFmpeg libraries directly; its Python
orchestrator and product-media helper are still an incomplete part of this
scope. Do not treat the existing renderer as completion of the migration.

Migration order:

1. **Implemented locally:** The renderer defaults to CPU/RAM, validates encoded MP4 stream
   properties with libavformat, and writes the SHA-256 provenance manifest in
   C++. `media_pipeline_cli` now sequences TTS, rendering, normalization, stream
   and provenance checks, frame extraction, luma analysis, and QA report writing.
   The Python entry point delegates to it for compatibility; upload preview
   helpers remain Python.
2. **Implemented locally:** C++ owns loudness-report parsing and policy,
   FFmpeg measurement and normalization, stream probing, manifest/source hash
   validation, review-frame/contact-sheet extraction, luma checks, and atomic
   QA-report assembly. Python scripts are compatibility entry points that call
   the native tools. The Python pipeline and dashboard now delegate sequencing
   to `media_pipeline_cli`.
3. **Implemented locally:** Reviewed queue processing and static product-gallery
   staging are native. C++ owns public-address validation, bounded HTTPS fetch,
   image validation, deduplication, normalization, and atomic staging. The Python
   entry point is a compatibility wrapper; optional JavaScript gallery rendering
   lives in a separate bounded Playwright helper. Real gallery extraction and
   rights clearance remain unverified.
4. **Implemented locally:** C++ replaces Python TTS orchestration while keeping
   the TTS provider boundary explicit; it plans jobs and owns concurrency,
   provider invocation, FFmpeg conversion, ffprobe checks, and atomic output
   installation. The explicit provider adapter invokes `python -m edge_tts`
   using the selected interpreter; no alternative provider is tried.
5. Remove Python media dependencies only after no supported media target or
   application path imports or invokes them. Python template administration and
   the optional dashboard are outside this migration.

Each slice requires focused C++ tests, a full build, and an audit of every
Makefile/dashboard caller before deleting or bypassing an existing Python path.
Live publishing, real product assets, and production evidence remain separate
from implementation completion.

`make cpp-build` builds the renderer and native media/TTS adapters and runs
CTest. `make test`, `make verify-masters`, `make e2e`, `make e2e-publish`, and
`make queue` build the required native adapters before their entry points.
Direct dashboard/script invocation requires the native binaries to have been
built first; wrappers fail with a build instruction rather than falling back
to Python media implementations. Reviewed queue JSONL, path, storyboard-review,
and required-asset validation, exclusive locks, durable status, worker dispatch,
   and QA-result processing now run in C++. `scripts/process_url_queue.py` and
   `scripts/run_pipeline.py` are compatibility argument wrappers. Product-media static staging is native; optional JavaScript gallery rendering remains in Python.

- Renderer rejects missing scene/beat visuals before audio decode and no longer creates product-like fallback slates.
- Master audio is normalized with FFmpeg `loudnorm` to `-14 LUFS`, using `-1.5 dBTP` normalization headroom. The gate accepts integrated loudness within ±1 LU and requires measured true peak at or below `-1 dBTP`.
- All three masters are checked for expected H.264/AAC streams, dimensions, frame rate, duration, 48 kHz stereo audio, source-visual hashes, and master hashes.
- The pipeline extracts contact sheets and individual frames at five-second intervals. Contact tile luma ignores unused montage cells; every extracted frame is gated at minimum mean luma 12.0.
- A machine-readable `dist/qa_report.json` is written atomically only after every technical gate passes. Publishers re-run QA first.
- `make e2e-publish` previews uploads. `APPLY=1` is required for live uploader calls. Pruning requires `--apply`; frame cleanup removes only known generated files under `/tmp/thai_video_frames`.
- Queue jobs use JSONL manifests, reviewed storyboards, isolated assets/output, exclusive per-job locks and status, preview default, and render/QA only.
- Focused and full local test evidence includes normalization, QA-report, queue isolation, and missing-visual regression coverage.

**Not established by code or local checks:** Rights to imagery, factual accuracy, advertising compliance, provider account authorization, deployment, or production readiness. The current checkout lacks a reviewed product input set, so the real-product E2E pipeline was not run.

**AVX2 note:** The proposed weighted-sum overflow change was removed after checking the channel bounds: each 8-bit weighted sum plus rounding remains within unsigned 16-bit range. No algorithm change was justified by that proposed issue.
