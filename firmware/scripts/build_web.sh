#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WEB_DIR="${PROJECT_DIR}/apps/web_browser"
NPM_LOCK="${WEB_DIR}/package-lock.json"
NPM_INSTALL_LOCK="${WEB_DIR}/node_modules/.package-lock.json"
LOCK_FILE="${PROJECT_DIR}/toolchain.lock"

# shellcheck disable=SC1090
source "${LOCK_FILE}"

command -v npm >/dev/null || {
    echo "[ERR] npm is required to build firmware web assets."
    exit 1
}

actual_node_version="$(node --version)"
actual_node_version="${actual_node_version#v}"
actual_npm_version="$(npm --version)"
if { [ "${actual_node_version}" != "${NODE_VERSION}" ] ||
     [ "${actual_npm_version}" != "${NPM_VERSION}" ]; } &&
   [ "${OTAFLEET_TELEMETRY_ALLOW_TOOL_VERSION_MISMATCH:-0}" != "1" ]; then
    echo "[ERR] Frontend tool version mismatch"
    echo "      Node expected=${NODE_VERSION} actual=${actual_node_version}"
    echo "      npm  expected=${NPM_VERSION} actual=${actual_npm_version}"
    exit 1
fi

if [ ! -x "${WEB_DIR}/node_modules/.bin/tsc" ] ||
   [ ! -x "${WEB_DIR}/node_modules/.bin/vite" ] ||
   [ ! -f "${NPM_INSTALL_LOCK}" ] ||
   [ "${NPM_LOCK}" -nt "${NPM_INSTALL_LOCK}" ]; then
    echo "[WEB] Installing dependencies from package-lock.json"
    npm --prefix "${WEB_DIR}" ci
fi

echo "[WEB] Building production assets"
npm --prefix "${WEB_DIR}" run build

for asset in \
    dist/index.html \
    dist/assets/app.js \
    dist/assets/app.css; do
    [ -s "${WEB_DIR}/${asset}" ] || {
        echo "[ERR] Missing generated web asset: ${WEB_DIR}/${asset}"
        exit 1
    }
done
