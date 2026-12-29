#!/usr/bin/env bash
echo "Archived ESP32-S3 entry point. Select a DMIS31 profile with scripts/build_target.sh." >&2
exit 2

set -euo pipefail

BUILD_DIR_INPUT="${1:?ESP32-S3 build directory is required}"
VERSION="${2:?ESP32-S3 firmware version is required}"
PROFILE="${3:?ESP32-S3 profile is required}"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

[[ "${VERSION}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || {
	echo "[ERR] Invalid ESP32-S3 firmware version: ${VERSION}"
	exit 2
}
[ -d "${BUILD_DIR_INPUT}" ] || {
	echo "[ERR] ESP32-S3 build directory is unavailable: ${BUILD_DIR_INPUT}"
	exit 1
}
BUILD_DIR="$(cd "${BUILD_DIR_INPUT}" && pwd)"
APPLICATION_BUILD_DIR="${BUILD_DIR}/device_runtime"
SOURCE_BIN="${APPLICATION_BUILD_DIR}/zephyr/zephyr.signed.bin"
OUTPUT_DIR="${BUILD_DIR}/ota"
ARTIFACT_STEM="dmi-esp32s3-${PROFILE}-${VERSION}"
OUTPUT_BIN="${OUTPUT_DIR}/${ARTIFACT_STEM}.signed.bin"
OTAFLEET_SLOT_CAPACITY=$((0x4c0000))

[ -f "${SOURCE_BIN}" ] || {
	echo "[ERR] Signed ESP32-S3 application is unavailable: ${SOURCE_BIN}"
	exit 1
}
[ "$(stat -c '%s' "${SOURCE_BIN}")" -le "${OTAFLEET_SLOT_CAPACITY}" ] || {
	echo "[ERR] signed image exceeds MCUboot slot: ${SOURCE_BIN}" >&2
	exit 1
}
command -v west >/dev/null || {
	echo "[ERR] west is required to record linked module provenance."
	exit 1
}

mkdir -p "${OUTPUT_DIR}"
install -m 0644 "${SOURCE_BIN}" "${OUTPUT_BIN}"
ARTIFACT_SIZE="$(stat -c %s "${OUTPUT_BIN}")"
ARTIFACT_SHA256="$(sha256sum "${OUTPUT_BIN}" | awk '{print $1}')"
printf '%s  %s\n' "${ARTIFACT_SHA256}" "$(basename "${OUTPUT_BIN}")" \
	>"${OUTPUT_BIN}.sha256"
printf '{"schema":"dmi.otafleet.esp32s3-mcuboot.v1","version":"%s","profile":"%s","transport":"direct_wifi_https","recovery":"usb_serial_mcumgr","rollback":"mcuboot_swap_scratch","artifact":"%s","size":%s,"sha256":"%s"}\n' \
	"${VERSION}" "${PROFILE}" "$(basename "${OUTPUT_BIN}")" "${ARTIFACT_SIZE}" \
	"${ARTIFACT_SHA256}" >"${OUTPUT_BIN}.manifest.json"

SOURCE_URI="$(git -C "${PROJECT_DIR}" remote get-url origin)"
SOURCE_REVISION="$(git -C "${PROJECT_DIR}" rev-parse HEAD)"
TEMP_DIR="$(mktemp -d "${OUTPUT_DIR}/.package.XXXXXX")"
WEST_PROJECTS="${TEMP_DIR}/west-projects.tsv"
cleanup() {
	[ ! -f "${WEST_PROJECTS}" ] || unlink "${WEST_PROJECTS}"
	rmdir "${TEMP_DIR}"
}
trap cleanup EXIT
west list -f $'{name}\t{revision}\t{url}' >"${WEST_PROJECTS}"
python3 "${PROJECT_DIR}/scripts/generate_linked_firmware_sbom.py" \
	--artifact "${OUTPUT_BIN}" \
	--build-spdx "${OUTPUT_DIR}/spdx/build.spdx" \
	--modules-spdx "${OUTPUT_DIR}/spdx/modules-deps.spdx" \
	--sources-spdx "${OUTPUT_DIR}/spdx/zephyr.spdx" \
	--west-projects "${WEST_PROJECTS}" \
	--output "${OUTPUT_DIR}/${ARTIFACT_STEM}.spdx.json" \
	--name "dmi-esp32s3-${PROFILE}" \
	--version "${VERSION}" \
	--source-uri "${SOURCE_URI}" \
	--source-revision "${SOURCE_REVISION}"

echo "[ESP32S3-OTA] ${OUTPUT_BIN}"
echo "[ESP32S3-OTA] size=${ARTIFACT_SIZE} sha256=${ARTIFACT_SHA256}"
