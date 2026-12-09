#!/usr/bin/env bash
set -Eeuo pipefail

cat >&2 <<'MESSAGE'
Cross-repository workflow deployment has been retired. This repository must not
set secrets or push workflow changes to other repositories. Review the target
repository first and use docs/repository-rollout.md; apply changes there with
its authorized owner and exact repository scope.
MESSAGE
exit 2
