#!/usr/bin/env bash
set -euo pipefail

# Generic ESP-IDF Docker wrapper.
# Examples:
#   ./docker-idf.sh idf.py build
#   ./docker-idf.sh idf.py menuconfig
#
# Override image when needed:
#   IDF_DOCKER_IMAGE=espressif/idf:release-v5.5 ./docker-idf.sh idf.py build

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
IDF_DOCKER_IMAGE="${IDF_DOCKER_IMAGE:-espressif/idf:v6.0.2}"

if ! command -v docker >/dev/null 2>&1; then
    echo "ERROR: docker not found in PATH" >&2
    exit 127
fi

if [[ $# -eq 0 ]]; then
    set -- idf.py build
fi

TTY_ARGS=(-i)
if [[ -t 0 && -t 1 ]]; then
    TTY_ARGS=(-it)
fi

DOCKER_ARGS=(
    --rm
    "${TTY_ARGS[@]}"
    -v "${SCRIPT_DIR}:/project"
    -w /project
)

# Optional extra docker arguments, whitespace-separated.
# Example: DOCKER_EXTRA_ARGS='--network host'
if [[ -n "${DOCKER_EXTRA_ARGS:-}" ]]; then
    # shellcheck disable=SC2206
    EXTRA_ARGS=( ${DOCKER_EXTRA_ARGS} )
    DOCKER_ARGS+=("${EXTRA_ARGS[@]}")
fi

echo "[docker-idf] image: ${IDF_DOCKER_IMAGE}"
echo "[docker-idf] project: ${SCRIPT_DIR}"
exec docker run "${DOCKER_ARGS[@]}" "${IDF_DOCKER_IMAGE}" "$@"
