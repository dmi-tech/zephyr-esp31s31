#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$(cd ../.venv/bin && pwd):$PATH"
export ZEPHYR_BASE="$(cd ../zephyr && pwd)"
source toolchain.lock
export ZEPHYR_SDK_INSTALL_DIR="${ZEPHYR_SDK_INSTALL_DIR:-$(cd .. && pwd)/tools/zephyr-sdk-$ZEPHYR_SDK_VERSION}"
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
case "${1:-}" in
 --check-firmwares) bash scripts/check_environment.sh;exec python3 scripts/firmware_catalog.py "$@" ;;
 --firmware|--list-firmwares|--show-firmware) exec python3 scripts/firmware_catalog.py "$@" ;;
 dmis31-robot|dmis31-ota) bash scripts/check_environment.sh;exec bash scripts/build/dmis31.sh "$1" ;;
 *) echo 'Select a DMIS31 catalog entry with --firmware ID' >&2; exit 2;;
esac
