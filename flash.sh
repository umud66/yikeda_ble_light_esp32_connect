#!/usr/bin/env bash
set -euo pipefail

# 在宿主机使用 esptool 直接烧录固件，不依赖 Docker。
# Usage:
#   ./flash.sh /dev/ttyUSB0 flash
#   ./flash.sh /dev/ttyACM0 monitor
#
# Environment variables:
#   FLASH_BAUD=460800
#   ESPTOOL_CHIP=esp32
#   ESPTOOL_CMD=esptool

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
FLASH_BAUD="${FLASH_BAUD:-460800}"
ESPTOOL_CMD="${ESPTOOL_CMD:-esptool}"

PORT="${1:-}"
MODE="${2:-flash}"

if [[ -z "${PORT}" ]]; then
    echo "Usage: $0 /dev/ttyUSB0 [monitor|flash]" >&2
    echo "       $0 /dev/ttyACM0 [monitor|flash]" >&2
    exit 2
fi

if [[ ! -e "${PORT}" ]]; then
    echo "ERROR: serial device does not exist: ${PORT}" >&2
    echo "Available candidates:" >&2
    ls -1 /dev/ttyUSB* /dev/ttyACM* 2>/dev/null >&2 || true
    exit 2
fi

case "${MODE}" in
    monitor|flash) ;;
    *)
        echo "ERROR: mode must be 'monitor' or 'flash'" >&2
        exit 2
        ;;
esac

FLASH_ARGS_FILE="${SCRIPT_DIR}/build/flash_args"
FLASHER_ARGS_FILE="${SCRIPT_DIR}/build/flasher_args.json"
if [[ ! -f "${FLASH_ARGS_FILE}" || ! -f "${FLASHER_ARGS_FILE}" ]]; then
    echo "ERROR: build artifacts are missing; run ./build.sh first" >&2
    exit 2
fi

# 优先从当前构建产物读取目标芯片，必要时可用 ESPTOOL_CHIP 手动覆盖。
ESPTOOL_CHIP="${ESPTOOL_CHIP:-}"
if [[ -z "${ESPTOOL_CHIP}" ]]; then
    ESPTOOL_CHIP="$(sed -nE 's/.*"chip"[[:space:]]*:[[:space:]]*"([^"]+)".*/\1/p' "${FLASHER_ARGS_FILE}" | head -n 1)"
fi
if [[ -z "${ESPTOOL_CHIP}" ]]; then
    echo "ERROR: could not determine target chip from ${FLASHER_ARGS_FILE}" >&2
    exit 2
fi

if ! command -v "${ESPTOOL_CMD}" >/dev/null 2>&1; then
    echo "ERROR: esptool command not found: ${ESPTOOL_CMD}" >&2
    echo "Install it with: brew install esptool" >&2
    exit 127
fi

echo "[flash] port:  ${PORT}"
echo "[flash] baud:  ${FLASH_BAUD}"
echo "[flash] chip:  ${ESPTOOL_CHIP}"
echo "[flash] mode:  ${MODE}"

# ESP-IDF 构建时生成 flash_args，其中包含 bootloader、分区表、应用镜像的
# 地址及 Flash 参数。切换到 build 目录后，esptool 的 @ 文件语法会原样读取这些参数。
(
    cd "${SCRIPT_DIR}/build"
    "${ESPTOOL_CMD}" --chip "${ESPTOOL_CHIP}" --port "${PORT}" --baud "${FLASH_BAUD}" \
        --before default-reset --after hard-reset write-flash @flash_args
)

if [[ "${MODE}" == "monitor" ]]; then
    exec "${SCRIPT_DIR}/monitor.sh" "${PORT}"
fi
