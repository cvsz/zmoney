# Dashboard Hardening Implementation Record

**Outcome:** Implemented in the working tree and covered by the focused server suite.

- Mutating routes fail closed unless `ZMONEY_DASHBOARD_TOKEN` is configured and the constant-time bearer check passes.
- Upload bodies are bounded, media extension/signature checked, written to `assets/`, and cannot overwrite existing assets.
- Output serving is MP4-only and constrained to `dist/`; runtime storyboard state is isolated under ignored `.tmp/`.
- The UI sends the token only in the Authorization header and escapes storyboard values before rendering.
- Dashboard bind defaults to loopback. Subprocess failures are returned without exposing exception details.
- Focused evidence: `tests/test_server.py` and related `tests/test_video_pipeline.py` cases pass in the full suite.

**Known boundary:** The application remains an optional local example. A configured token does not provide multi-user identity, CSRF protection for a public deployment, or production session management. Do not expose the dashboard publicly without a separate deployment security design.
