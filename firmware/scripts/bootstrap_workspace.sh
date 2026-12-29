#!/usr/bin/env bash
# Creates or repairs the west workspace (the parent directory of this repo):
# .venv, west update to the pinned manifest, Python requirements, board patches.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKSPACE_DIR="$(cd "${PROJECT_DIR}/.." && pwd)"
cd "${WORKSPACE_DIR}"

source "$PROJECT_DIR/toolchain.lock"
if [[ -L .venv || -L .west ]]; then
    echo "A DMIS31 workspace cannot reuse a linked venv or manifest" >&2
    exit 2
fi
if [[ -d .venv ]]; then
    if ! grep -Fq "$WORKSPACE_DIR/.venv" .venv/pyvenv.cfg ||
       ! grep -Fq "$WORKSPACE_DIR/.venv" .venv/bin/activate; then
        echo "Moved venv. Preserve the previous .venv outside this workspace before bootstrap" >&2
        exit 2
    fi
else
    python3 -m venv "$WORKSPACE_DIR/.venv"
fi
# shellcheck disable=SC1091
source .venv/bin/activate
pip install -q "west==$WEST_VERSION"
[ -d .west ] || west init -l "$(basename "${PROJECT_DIR}")"
[ "$(realpath "$(west config manifest.path)")" = "$(realpath "$PROJECT_DIR")" ] ||
    { echo "Wrong west manifest in this workspace" >&2; exit 2; }
west update --narrow
pip install -q -r zephyr/scripts/requirements-base.txt -r zephyr/scripts/requirements-build-test.txt \
    "cmake==$CMAKE_VERSION" "ninja==$NINJA_PACKAGE_VERSION" Pillow==13.0.0 esptool==5.7.0 imgtool==2.5.2 \
    pyserial==3.5 cbor2==6.3.0
python "$PROJECT_DIR/scripts/robot_dependencies.py" "$@"

for dir in zephyr:zephyr hal_espressif:modules/hal/espressif; do
    patches=("${PROJECT_DIR}/patches/${dir%%:*}"/*.patch)
    [ -e "${patches[0]}" ] || continue
    python3 -B "$PROJECT_DIR/scripts/check_patch_stack.py" --apply "${dir#*:}" "${patches[@]}"
done
"${PROJECT_DIR}/scripts/check_environment.sh"
