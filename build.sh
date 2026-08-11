#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TARGET="${1:-${IDF_TARGET:-esp32}}"

cd "${SCRIPT_DIR}"

echo "[build] target: ${TARGET}"
"${SCRIPT_DIR}/docker-idf.sh" idf.py set-target "${TARGET}"
"${SCRIPT_DIR}/docker-idf.sh" idf.py build
