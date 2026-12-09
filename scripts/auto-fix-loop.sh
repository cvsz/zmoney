#!/usr/bin/env bash
set -Eeuo pipefail

cat >&2 <<'MESSAGE'
This cross-repository auto-fix script has been retired because it could modify,
commit, and push changes to unrelated repositories. It now performs no network
or filesystem mutations. Run the repository's documented local checks instead:

  python3 scripts/validate_repo.py

For an established repository, follow docs/repository-rollout.md and review each
change in that repository before applying it.
MESSAGE
exit 2
