#!/usr/bin/env bash
echo "Archived ESP32-S3 entry point. Select a DMIS31 profile with scripts/build_target.sh." >&2
exit 2

# Internal build module; invoke scripts/build_target.sh, not this file.
: "${PROJECT_DIR:?Use scripts/build_target.sh}"

require_esp32s3_signing_key() {
	SIGNING_KEY="${ESP32S3_MCUBOOT_KEY_FILE:-}"
	[ -n "${SIGNING_KEY}" ] || {
		echo "[ERR] ESP32S3_MCUBOOT_KEY_FILE must point to an RSA-2048 private key."
		exit 1
	}
	case "${SIGNING_KEY}" in
	/*) ;;
	*)
		echo "[ERR] ESP32S3_MCUBOOT_KEY_FILE must be an absolute path."
		exit 1
		;;
	esac
	[ -r "${SIGNING_KEY}" ] || {
		echo "[ERR] MCUboot signing key is not readable: ${SIGNING_KEY}"
		exit 1
	}
}

resolve_esp32s3_profile() {
	local profile="$1"

	case "${profile}" in
	''|*[!a-z0-9-]*|-*|*-)
		echo "[ERR] Invalid ESP32-S3 profile: ${profile}" >&2
		return 2
		;;
	esac
	local profile_dir="${DEVICE_RUNTIME_DIR}/profiles/${profile}"
	[ -r "${profile_dir}/profile.conf" ] || {
		echo "[ERR] Unknown ESP32-S3 profile: ${profile}" >&2
		return 2
	}
	printf '%s\n' "${profile_dir}"
}

build_esp32s3_runtime() {
	local build_dir="$1"
	local version="$2"
	local profile="$3"
	local profile_dir="$4"
	local profile_overlay="${profile_dir}/profile.overlay"
	local build_pristine_policy
	local -a profile_cmake=()

	python3 "${PROJECT_DIR}/scripts/check_board_isolation.py"

	# Profile capability, not a board/device-name branch. Generate full assets
	# before CMake consumes them; the production OTA runtime remains the owner.
	if grep -Eq '^CONFIG_OTAFLEET_WEB_DASHBOARD=y[[:space:]]*$' "${profile_dir}/profile.conf"; then
		"${PROJECT_DIR}/scripts/build_web.sh"
	fi

	if [ -r "${profile_overlay}" ]; then
		profile_cmake+=(
			-Ddevice_runtime_EXTRA_DTC_OVERLAY_FILE="${profile_overlay}"
		)
	fi
	build_pristine_policy="$(select_signing_pristine_policy "${build_dir}")"
	export OTAFLEET_RELEASE_VERSION="${version}"
	west build -d "${build_dir}" -b esp32s3_devkitc/esp32s3/procpu \
		"${DEVICE_RUNTIME_DIR}" -p "${build_pristine_policy}" --sysbuild -- \
		-DSB_CONF_FILE="${DEVICE_RUNTIME_DIR}/sysbuild.conf" \
		-Dmcuboot_EXTRA_CONF_FILE="${MCUBOOT_COMMON_CONF};${MCUBOOT_ESP32S3_CONF}" \
		-Dmcuboot_EXTRA_DTC_OVERLAY_FILE="${MCUBOOT_ESP32S3_OVERLAY}" \
		-Dmcuboot_EXTRA_ZEPHYR_MODULES="${MCUBOOT_WATCHDOG_MODULE}" \
		-Ddevice_runtime_EXTRA_CONF_FILE="${profile_dir}/profile.conf" \
		-DCONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="\"${version}+0\"" \
		-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE="\"${SIGNING_KEY}\"" \
		"${profile_cmake[@]}"
	if grep -Eq '^CONFIG_OTAFLEET_WEB_DASHBOARD=y[[:space:]]*$' "${profile_dir}/profile.conf"; then
		grep -qx 'CONFIG_OTAFLEET_WEB_DASHBOARD=y' \
			"${build_dir}/device_runtime/zephyr/.config" || {
			echo "[ERR] Requested dashboard was disabled by Kconfig; refusing to package."
			return 1
		}
	fi
	python3 "${PROJECT_DIR}/scripts/check_board_isolation.py" \
		--compile-commands "${build_dir}/device_runtime/compile_commands.json" \
		--compile-commands "${build_dir}/mcuboot/compile_commands.json"
	python3 "${PROJECT_DIR}/scripts/verify_esp32s3_ota_layout.py" \
		--build-dir "${build_dir}"
	generate_firmware_spdx "${build_dir}" "${DEVICE_RUNTIME_DIR}" device_runtime
	python3 "${PROJECT_DIR}/scripts/verify_runtime_version.py" \
		--build-dir "${build_dir}" --version "${version}"
	"${PROJECT_DIR}/scripts/package_esp32s3_ota.sh" \
		"${build_dir}" "${version}" "${profile}"
	persist_signing_identity_marker "${build_dir}"
}

case "${TARGET}" in
esp32s3-ota)
	ESP32S3_FIRMWARE_VERSION="${ESP32S3_FIRMWARE_VERSION:-1.0.0}"
	ESP32S3_PROFILE="${ESP32S3_PROFILE:-base-ota}"
	require_semver ESP32S3_FIRMWARE_VERSION "${ESP32S3_FIRMWARE_VERSION}"
	require_esp32s3_signing_key
	ESP32S3_PROFILE_DIR="$(resolve_esp32s3_profile "${ESP32S3_PROFILE}")"
	BUILD_DIR="${PROJECT_DIR}/build/esp32s3/direct-wifi/${ESP32S3_PROFILE}"
	if [[ -n ${OTAFLEET_MAINTENANCE_BUILD_DIR:-} ]]; then
		# Local baseline repair builds must never replace published profile bytes.
		BUILD_DIR=$(python3 - "${PROJECT_DIR}" "${OTAFLEET_MAINTENANCE_BUILD_DIR}" <<'PY'
from pathlib import Path
import sys
root = Path(sys.argv[1]) / 'build/esp32s3/maintenance'
path = Path(sys.argv[2])
if (not path.is_absolute() or '..' in path.parts or root not in path.parents
        or any(p.is_symlink() for p in (path, *path.parents))):
    raise SystemExit('[ERR] maintenance build must be inside this board build/esp32s3/maintenance without symlinks')
print(path)
PY
		)
	fi
	build_esp32s3_runtime "${BUILD_DIR}" "${ESP32S3_FIRMWARE_VERSION}" \
		"${ESP32S3_PROFILE}" "${ESP32S3_PROFILE_DIR}"
	echo "[OK] ESP32-S3 direct Wi-Fi OTA ${ESP32S3_FIRMWARE_VERSION} + MCUboot: ${BUILD_DIR}"
	;;
esp32s3-all)
	ESP32S3_FIRMWARE_VERSION="${ESP32S3_FIRMWARE_VERSION:-1.0.0}"
	require_semver ESP32S3_FIRMWARE_VERSION "${ESP32S3_FIRMWARE_VERSION}"
	require_esp32s3_signing_key
	while IFS= read -r ESP32S3_PROFILE_DIR; do
		ESP32S3_PROFILE="$(basename "${ESP32S3_PROFILE_DIR}")"
		BUILD_DIR="${PROJECT_DIR}/build/esp32s3/direct-wifi/${ESP32S3_PROFILE}"
		build_esp32s3_runtime "${BUILD_DIR}" "${ESP32S3_FIRMWARE_VERSION}" \
			"${ESP32S3_PROFILE}" "${ESP32S3_PROFILE_DIR}"
	done < <(find "${DEVICE_RUNTIME_DIR}/profiles" -mindepth 2 -maxdepth 2 \
		-name profile.conf -printf '%h\n' | sort)
	echo "[OK] All ESP32-S3 profiles built at version ${ESP32S3_FIRMWARE_VERSION}."
	;;
esp32s3-provision)
	BUILD_DIR="${OTAFLEET_PROVISION_BUILD_DIR:-}"
	BUNDLE_DIR="${OTAFLEET_PROVISIONING_BUNDLE_DIR:-}"
	require_esp32s3_signing_key
	[[ "${BUILD_DIR}" == /dev/shm/otafleet-esp32s3-provision.*/build ]] || {
		echo "[ERR] factory provisioner build directory must be an isolated tmpfs path."
		exit 1
	}
	[[ "${BUNDLE_DIR}" == /dev/shm/otafleet-esp32s3-provision.*/bundle ]] || {
		echo "[ERR] factory provisioning bundle must be an isolated tmpfs path."
		exit 1
	}
	[[ -f "${BUNDLE_DIR}/otafleet_provisioning_bundle.h" ]] || {
		echo "[ERR] factory provisioning bundle is missing."
		exit 1
	}
	west build -d "${BUILD_DIR}" -b esp32s3_devkitc/esp32s3/procpu \
		"${PROJECT_DIR}/apps/provisioner" \
		-p "${PRISTINE_POLICY}" --sysbuild -- \
		-DSB_CONF_FILE="${PROJECT_DIR}/apps/provisioner/sysbuild.conf" \
		-DOTAFLEET_PROVISIONING_BUNDLE_DIR="${BUNDLE_DIR}" \
		-DCONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION='"0.0.0+0"' \
		-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE="\"${SIGNING_KEY}\"" \
		-Dmcuboot_EXTRA_CONF_FILE="${MCUBOOT_COMMON_CONF};${MCUBOOT_ESP32S3_CONF}" \
		-Dmcuboot_EXTRA_DTC_OVERLAY_FILE="${MCUBOOT_ESP32S3_OVERLAY}" \
		-Dmcuboot_EXTRA_ZEPHYR_MODULES="${MCUBOOT_WATCHDOG_MODULE}"
	echo "[OK] ESP32-S3 factory Wi-Fi provisioner built in tmpfs"
	;;
esac
