#!/usr/bin/env bash
# Checks the tools and pinned revisions against toolchain.lock.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKSPACE_DIR="$(cd "${PROJECT_DIR}/.." && pwd)"
# shellcheck disable=SC1091
source "${PROJECT_DIR}/toolchain.lock"

fail() { echo "[ERR] $*" >&2; exit 1; }
check() {
    [ "$2" = "$3" ] ||
        fail "$1 version mismatch: expected $2, got $3"
}

for c in west cmake ninja python3 git; do
    command -v "$c" >/dev/null || fail "required command not found: $c (activate ${WORKSPACE_DIR}/.venv)"
done
check west "${WEST_VERSION}" "$(west --version | sed -n 's/^West version: v//p')"
check Python "${PYTHON_VERSION}" "$(python3 --version | sed -n 's/^Python //p')"
check CMake "${CMAKE_VERSION}" "$(cmake --version | sed -n '1s/^cmake version //p')"
check ninja-package "$NINJA_PACKAGE_VERSION" "$(python3 -c 'from importlib.metadata import version;print(version("ninja"))')"
check Ninja "${NINJA_VERSION}" "$(ninja --version)"
sdk="${ZEPHYR_SDK_INSTALL_DIR:-$WORKSPACE_DIR/tools/zephyr-sdk-$ZEPHYR_SDK_VERSION}"
check SDK "$ZEPHYR_SDK_VERSION" "$(cat "$sdk/sdk_version")"
test -x "$sdk/gnu/riscv64-zephyr-elf/bin/riscv64-zephyr-elf-gcc" || fail "RISC-V GCC required"

topdir="$(cd "${PROJECT_DIR}" && west topdir 2>/dev/null)" || fail "not inside a west workspace"
[ "$(realpath "${topdir}")" = "${WORKSPACE_DIR}" ] || fail "build must use this board's own workspace (${WORKSPACE_DIR})"
for p in zephyr modules/hal/espressif; do
    [ ! -L "${WORKSPACE_DIR}/$p" ] || fail "symlinked dependency is forbidden: $p"
done
check zephyr "${ZEPHYR_REVISION}" "$(git -C "${WORKSPACE_DIR}/zephyr" rev-parse HEAD)"
check hal_espressif "${HAL_ESPRESSIF_REVISION}" "$(git -C "${WORKSPACE_DIR}/modules/hal/espressif" rev-parse HEAD)"

for dir in zephyr:zephyr hal_espressif:modules/hal/espressif; do
    patches=("${PROJECT_DIR}/patches/${dir%%:*}"/*.patch)
    [ -e "${patches[0]}" ] || continue
    python3 -B "$PROJECT_DIR/scripts/check_patch_stack.py" "${WORKSPACE_DIR}/${dir#*:}" "${patches[@]}" ||
        fail "board patch stack not applied (run scripts/bootstrap_workspace.sh)"
done
echo "[ENV] zephyr ${ZEPHYR_REVISION:0:12}, hal_espressif ${HAL_ESPRESSIF_REVISION:0:10}, SDK ${ZEPHYR_SDK_VERSION}"
