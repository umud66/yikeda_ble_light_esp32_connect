#!/usr/bin/env bash
set -euo pipefail

# Open only the ESP-IDF serial monitor in Docker.
# Usage: ./monitor.sh /dev/ttyUSB0

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
IDF_DOCKER_IMAGE="${IDF_DOCKER_IMAGE:-espressif/idf:latest}"
PORT="${1:-}"

if [[ -z "${PORT}" ]]; then
    echo "Usage: $0 /dev/ttyUSB0" >&2
    exit 2
fi

if [[ ! -e "${PORT}" ]]; then
    echo "ERROR: serial device does not exist: ${PORT}" >&2
    exit 2
fi

TTY_ARGS=(-i)
if [[ -t 0 && -t 1 ]]; then
    TTY_ARGS=(-it)
fi

DOCKER_ARGS=(
    --rm
    "${TTY_ARGS[@]}"
    --device "${PORT}:${PORT}"
    -v "${SCRIPT_DIR}:/project"
    -w /project
)

if [[ -n "${DOCKER_EXTRA_ARGS:-}" ]]; then
    # shellcheck disable=SC2206
    EXTRA_ARGS=( ${DOCKER_EXTRA_ARGS} )
    DOCKER_ARGS+=("${EXTRA_ARGS[@]}")
fi

echo "[monitor] image: ${IDF_DOCKER_IMAGE}"
echo "[monitor] port:  ${PORT}"
exec docker run "${DOCKER_ARGS[@]}" "${IDF_DOCKER_IMAGE}" idf.py -p "${PORT}" monitor
