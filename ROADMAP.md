# Roadmap

This template stays language-agnostic while providing production-grade **repository foundations**.

## Foundation

- [x] Repository documentation baseline
- [x] Security and contribution policies
- [x] Issue and pull request templates
- [x] CI and security workflow baseline
- [x] Dependabot configuration
- [x] Release guidance and release-note configuration
- [x] Docker and task-runner placeholders
- [x] Architecture/development/release documentation structure
- [x] Immutable SHA pinning for baseline GitHub Actions
- [x] Repository structure and local Markdown-link validation
- [x] GitHub administration apply/verify automation
- [x] Protected-default-branch policy baseline
- [x] ZEAZ cross-agent execution framework
- [x] Reusable AI guides/playbooks/prompts
- [x] Discovery-first skills/component/plugin catalog scaffold
- [x] Safe rollout guidance for existing repositories

## Reusable first-project startup

- [x] Identity bootstrap with dry-run, explicit apply, and idempotence
- [x] Safe ownership/security issue-link replacement
- [x] Optional project profiles and adoption guide
- [x] Bootstrap tests in baseline CI
- [x] Repository administration verification helper
- [ ] Validate production-capable per-stack adapters in generated repositories
- [ ] Add end-to-end fixture verification for each adopted stack

## Future optional modules

- [ ] Language-specific starter packs
- [ ] Infrastructure-as-code starter packs
- [ ] Kubernetes and Helm starter packs
- [ ] SBOM/provenance workflows
- [ ] Release signing and artifact attestation
- [ ] OpenSSF Scorecard workflow
- [ ] Container vulnerability scanning
- [ ] Documentation site starter
- [ ] Monorepo profile
- [ ] Service/API profile
- [ ] Web application profile
- [ ] Library/SDK profile
- [ ] Machine-readable skill catalog/version index when real catalog scale justifies it
- [ ] Benchmark/reference-set framework when there are real scenarios to measure

Generated repositories should adopt only modules appropriate to their stack, threat model, operating environment, and compliance needs.

## Optional Thai Video Engine example (not part of template readiness)

- [x] Dashboard mutation authorization and bounded media uploads
- [x] Require source visuals instead of generated fallback slates
- [x] Bind rendered masters to source-asset hashes and validate media properties before publishing
- [x] Normalize master audio and gate integrated loudness / true peak
- [x] Default C++ rendering to CPU/RAM, keep CUDA/VAAPI opt-in, and validate encoded MP4 properties natively
- [x] Generate the asset/master SHA-256 provenance manifest atomically in the C++ renderer
- [x] Extract individual review frames, gate frame/contact luma, and write a machine-readable QA report
- [x] Add an explicit QA-gated publisher target and safe frame cleanup
- [x] Make archive pruning opt-in and disable unsafe legacy cross-repository automation
- [x] Add operator-confirmed gallery image staging with HTTPS/public-host/size limits and no synthetic fallbacks; optional bounded Playwright fallback is implemented, while real-site browser extraction remains unverified
- [ ] Provide rights-cleared visual assets and complete human compliance review
- [x] Process reviewed queue manifests with isolated assets/output, locks, preview default, and QA-only execution
- [ ] Verify real local end-to-end media rendering on an approved input set
- [x] Migrate E2E sequencing, media QA, TTS job planning, reviewed queue execution, and product-gallery staging to C++; retain Python compatibility entry points and the bounded Playwright HTML helper
- [ ] Verify native product-gallery staging against an approved, rights-cleared real product page and complete human review
- [ ] Benchmark rendering throughput and peak RAM/VRAM against an approved baseline
- [ ] Complete local real-product E2E on reviewed inputs; synthetic fixtures do not qualify
- [ ] Verify Windows runtime, hosted exact-head CI, operational controls, and release evidence
- [ ] Implement the proposed Stripe sandbox billing and price calculator after resolving credential, identity, ledger, and ownership gates

These items do not change the reusable template's production-readiness status.
