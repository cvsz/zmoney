#!/usr/bin/env bash
set -Eeuo pipefail

# Compatibility entrypoint. Source files live in this repository; this script
# must never regenerate or overwrite them.
REPO_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${REPO_ROOT}/build"
BUILD_JOBS="${BUILD_JOBS:-$(nproc 2>/dev/null || printf '4')}"

usage() {
    cat <<'USAGE'
Usage: ./setup_thai_video_engine.sh [--build-dir PATH] [--help]

Configure and build the checked-in renderer. This command does not install
system packages, generate source files, or write outside the selected build
folder. Install documented prerequisites separately before running it.

Environment:
  BUILD_JOBS   Parallel build jobs (default: available CPU count)
USAGE
}

while (($#)); do
    case "$1" in
        --build-dir)
            if (($# < 2)); then
                printf '[ERROR] --build-dir requires a path.\n' >&2
                exit 2
            fi
            BUILD_DIR="$2"
            shift 2
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            printf '[ERROR] Unsupported argument: %s\n' "$1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if ! [[ "$BUILD_JOBS" =~ ^[1-9][0-9]*$ ]]; then
    printf '[ERROR] BUILD_JOBS must be a positive integer.\n' >&2
    exit 2
fi

case "$BUILD_DIR" in
    /*) ;;
    *) BUILD_DIR="${REPO_ROOT}/${BUILD_DIR}" ;;
esac

cmake -S "$REPO_ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --parallel "$BUILD_JOBS"
printf '[OK] Renderer build completed: %s/render_thai_video\n' "$BUILD_DIR"
