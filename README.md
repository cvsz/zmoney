# zmoney — reusable GitHub template

This repository is a **reusable GitHub project template**. It also contains an optional Thai Video Engine example used to exercise local Python, C++20, and media workflows. The example does not change the template's generic governance or make this repository a deployable service.

## Create a new project

1. Click **Use this template** on GitHub and clone the generated repository.
2. Preview project initialization:

   ```bash
   python3 scripts/bootstrap.py --name my-service --owner my-org --codeowner my-org/maintainers --description 'New service'
   ```

3. Apply explicitly, inspect the diff, and review ownership/security files:

   ```bash
   python3 scripts/bootstrap.py --name my-service --owner my-org --codeowner my-org/maintainers --description 'New service' --apply
   make validate-template
   ```

4. Select an optional [project profile](docs/profiles.md), replace placeholder `Makefile` / `Dockerfile`, and complete the [Implementation Checklist](IMPLEMENTATION-CHECKLIST.md).
5. Configure and verify repository administration controls from an authenticated GitHub admin identity:

   ```bash
   gh variable set INDEPENDENT_REVIEWER --repo my-org/my-service --body reviewer-login
   python3 scripts/github_admin.py --repo my-org/my-service --apply
   ```

6. Add stack-specific CI, security, release, deployment, backup/restore, rollback, monitoring, and operational evidence.

See the complete [startup guide](docs/startup.md).

## Optional Thai Video Engine example

The local example combines a FastAPI dashboard, a C++20 FFmpeg renderer, Thai text rendering, Edge TTS, and strict output checks. It requires Python, CMake, a C++20 compiler, FFmpeg development libraries, FreeType, HarfBuzz, ICU, and a Thai font. See [Thai Video Engine development](docs/development.md) for setup and limitations.

Video rendering defaults to CPU decode/encode and system RAM; CUDA/VAAPI is opt-in with `build/render_thai_video --hw`. The C++ renderer validates each MP4's streams, dimensions, frame rate, audio format, and duration after encoding, then atomically writes the SHA-256 provenance manifest. `build/media_pipeline_cli` sequences TTS, rendering, audio normalization, frame extraction, luma checks, and QA reporting; `scripts/run_pipeline.py` remains a compatibility entry point for that native pipeline. `build/product_media_cli` owns bounded product-gallery fetching, validation, deduplication, normalization, and staging; the Python entry point delegates to it and provides the optional Playwright HTML-rendering helper for JavaScript galleries. Upload previews remain separate.
Stripe sandbox checkout is implemented behind explicit sandbox-only configuration. The catalog, pricing assumptions, credential prerequisites, and release gates are recorded in the [Stripe sandbox income plan](docs/superpowers/plans/2026-12-09-stripe-sandbox-income.md). It is not a live-sales or production-readiness claim.

Mutations in the dashboard are disabled until `ZMONEY_DASHBOARD_TOKEN` contains a token of at least 32 characters. Start the dashboard for the `bot.zeaz.dev` service after installing `scripts/requirements.txt`:

```bash
export ZMONEY_DASHBOARD_TOKEN="$(python3 -c 'import secrets; print(secrets.token_urlsafe(32))')"
make serve PYTHON=.venv/bin/python APP_PORT=8000
```

The dashboard is served by `app.server:app` and listens on `0.0.0.0:8000` for the Cloudflare Free ingress. Keep the origin port private and expose it only through the approved Cloudflare route. The live hostname is `https://bot.zeaz.dev/`.

The renderer requires an image or video asset for every storyboard scene/beat and a human-reviewed storyboard. The default E2E path uses native C++ TTS and audio-quality adapters around the configured Edge TTS provider and FFmpeg, normalizes audio to `-14 LUFS` with `-1.5 dBTP` normalization headroom, verifies integrated loudness within ±1 LU and true peak at or below `-1 dBTP`, creates a visual provenance manifest, probes all three masters, extracts contact sheets plus review frames, checks luma, and writes `dist/qa_report.json` only after every gate passes. Build the native programs with `make cpp-build` before dashboard rendering. Review frames remain in `/tmp/thai_video_frames` until `make e2e-clean`. It does not publish or prune files. `make e2e-publish` re-runs QA and previews uploads; `make e2e-publish APPLY=1` performs live uploads. Real product imagery and compliance review remain operator inputs; a successful local render is not evidence of legal review, deployment, or production readiness.

## Included

- Issue and pull request templates
- CODEOWNERS and governance guidance
- Security and support policies
- CI repository-baseline validation
- CodeQL security scanning
- Dependency Review
- Dependabot configuration
- Immutable SHA pinning for baseline GitHub Actions
- Release guidance and release-note configuration
- Repository structure and local Markdown-link validation
- GitHub administration automation with read-back verification
- Conventional commit / PR guidance
- Documentation, ADR, changelog, and roadmap structure
- Environment example
- Dockerfile and project-identity Makefile placeholders for generated repositories
- Cloudflare/Terraform ownership contract
- Cross-agent ZEAZ engineering execution layer
- Reusable skill/catalog structure
- Opt-in safe weekly template-update PRs for generated repositories

## Repository administration gate

`scripts/github_admin.py` is dry-run by default.

Set `INDEPENDENT_REVIEWER` to a valid GitHub login that is independent of the pull request author. The workflow's `verify-independent-approval` job checks that the latest review from this account approves the exact current head; make this status check required in branch protection.

Apply and verify:

```bash
gh variable set INDEPENDENT_REVIEWER --repo OWNER/REPO --body reviewer-login
python3 scripts/github_admin.py --repo OWNER/REPO --apply
```

Verify without mutation:

```bash
python3 scripts/github_admin.py --repo OWNER/REPO --verify
```

The helper is designed to enforce or verify:

- pull-request review before merge
- CODEOWNERS review
- stale-review dismissal
- approval after the latest push
- conversation resolution
- strict required status checks
- administrator enforcement
- no force pushes
- no protected-branch deletion
- Dependabot vulnerability alerts/security fixes
- private vulnerability reporting
- secret scanning/push protection when available
- read-only default Actions token permissions
- Actions cannot approve pull requests

Presence of this script is not evidence that a generated repository is configured. The effective settings must be read back successfully.

See [GitHub repository administration gate](docs/ai/guides/github-repository-admin.md).

## AI engineering execution layer

- [ZEAZ engineering execution framework](ZEAZ-INTRODUCTION.md)
- [Repository agent contract](AGENTS.md)
- [Claude Code instructions](CLAUDE.md)
- [OpenCode instructions](OPENCODE.md)
- [Reusable AI playbooks and prompts](docs/ai/README.md)
- [ECC integration](docs/ai/guides/ecc-integration.md)
- [ZEAZ skills catalog](skills/README.md)

These files guide execution and evidence handling. They are not production-readiness evidence by themselves.

## DNS and public hostnames

Do not add duplicate Cloudflare/DNS ownership to a generated project. Public DNS and shared tunnel ingress must have one designated owning repository.

See [Cloudflare and Terraform ownership](docs/cloudflare-terraform.md).

## Template limitations

- CI validates template structure plus the optional Thai Video Engine example; generated projects must add their own application lint/build/test/security checks.
- The included Dockerfile and application Makefile targets are placeholders and must not ship unchanged.
- The optional Thai Video Engine targets are example-specific; generated repositories should remove or adapt them for their own stack.
- Shared infrastructure remains owned by the designated infrastructure repository.
- `scripts/github_admin.py` requires an authenticated GitHub identity with repository Administration permission.
- A green CI run proves only the checks that actually ran; it does not prove application production readiness.
- Generated repositories must independently verify deployment, rollback, backup/restore, observability, security, capacity, and incident-response gates that apply to the real system.

## Repository structure

```text
.github/
  ISSUE_TEMPLATE/
  workflows/
  CODEOWNERS
  PULL_REQUEST_TEMPLATE.md
  dependabot.yml
  release.yml
docs/
  adr/
  ai/
    guides/
    playbooks/
    prompts/
  architecture.md
  development.md
  release.md
  repository-rollout.md
  startup.md
scripts/
  bootstrap.py
  github_admin.py
  validate_repo.py
  run_pipeline.py
  verify_rendered_masters.py
app/
  server.py
  static/
src/
  C++20 renderer
skills/
components.d/
plugins.d/
AGENTS.md
CLAUDE.md
OPENCODE.md
ZEAZ-INTRODUCTION.md
ecc-install.json
CHANGELOG.md
CODE_OF_CONDUCT.md
CONTRIBUTING.md
GOVERNANCE.md
IMPLEMENTATION-CHECKLIST.md
LICENSE
Makefile
README.md
ROADMAP.md
SECURITY.md
```

## Principles

- Secure by default
- Least privilege
- Immutable/reproducible automation where practical
- Small, reviewable pull requests
- Documentation as part of delivery
- Evidence-backed readiness claims
- No weakening of security gates merely to make CI green
- Explicit rollback/recovery practices
- Repository-specific policy is preserved when rolling the baseline into existing projects

## Rollout to existing repositories

Do not bulk-copy this template over an established repository.

Use the [repository rollout guide](docs/repository-rollout.md) to audit the target first and port only missing compatible controls.

## License

MIT. See `LICENSE`.
