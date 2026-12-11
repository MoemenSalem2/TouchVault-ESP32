#!/usr/bin/env bash
set -euo pipefail

# Flash prebuilt TouchVault binaries to an ESP32-U using esptool.
# Usage: ./flash.sh [serial_port]

PORT="${1:-}"
BAUD="${ESPBAUD:-460800}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
PREBUILT_DIR="${REPO_ROOT}/firmware/prebuilt"

BOOTLOADER="${PREBUILT_DIR}/bootloader.bin"
PART_TABLE="${PREBUILT_DIR}/partition-table.bin"
APP_BIN="${PREBUILT_DIR}/touchvault.bin"

for bin_file in "${BOOTLOADER}" "${PART_TABLE}" "${APP_BIN}"; do
  if [[ ! -f "${bin_file}" ]]; then
    echo "Error: missing prebuilt binary: ${bin_file}" >&2
    exit 1
  fi
done

ESPTOOL_CMD=()
if command -v esptool.py >/dev/null 2>&1; then
  ESPTOOL_CMD=(esptool.py)
elif command -v esptool >/dev/null 2>&1; then
  ESPTOOL_CMD=(esptool)
elif command -v python3 >/dev/null 2>&1; then
  ESPTOOL_CMD=(python3 -m esptool)
elif command -v python >/dev/null 2>&1; then
  ESPTOOL_CMD=(python -m esptool)
else
  echo "Error: esptool.py, esptool, or python3 not found on PATH." >&2
  exit 1
fi

ARGS=(--chip esp32)
if [[ -n "${PORT}" ]]; then
  ARGS+=(--port "${PORT}")
fi
ARGS+=(
  --baud "${BAUD}"
  --before default_reset
  --after hard_reset
  write_flash
  -z
  --flash_mode dio
  --flash_freq 40m
  --flash_size 4MB
  0x1000 "${BOOTLOADER}"
  0x8000 "${PART_TABLE}"
  0x10000 "${APP_BIN}"
)

echo "Flashing TouchVault prebuilt binaries to ESP32..."
"${ESPTOOL_CMD[@]}" "${ARGS[@]}"
echo "TouchVault flash complete."
