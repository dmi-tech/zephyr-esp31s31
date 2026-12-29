#!/usr/bin/env bash
# Internal build module; invoke scripts/build_target.sh, not this file.
: "${PROJECT_DIR:?Use scripts/build_target.sh}"

usage() {
    echo "Firmware catalog: $0 --list-firmwares | --show-firmware ID | --check-firmwares | --firmware ID"
    echo "Usage: $0 <esp32s3-ota|esp32s3-all|esp32s3-provision>"
}

require_semver() {
	local variable_name="$1"
	local version="$2"
	case "${version}" in
	''|*[!0-9.]*|.*|*.)
		echo "[ERR] ${variable_name} must be a semantic numeric version."
		exit 2
		;;
	esac
	[ "$(awk -F. '{print NF}' <<<"${version}")" -eq 3 ] || {
		echo "[ERR] ${variable_name} must contain major.minor.patch."
		exit 2
	}
}

generate_firmware_spdx() {
	local sysbuild_dir="$1"
	local application_source_dir="${2:-${PROJECT_DIR}/apps/device_runtime}"
	local application_name="${3:-app}"
	local application_build_dir="${sysbuild_dir}/${application_name}"
	local spdx_dir="${sysbuild_dir}/ota/spdx"

	# Sysbuild creates the application directory during its pristine configure,
	# so initialize the CMake file API afterwards and perform one incremental
	# configure/build before asking Zephyr for the source-linked SPDX set.
	mkdir -p "${spdx_dir}"
	west spdx --init -d "${application_build_dir}"
	cmake -S "${application_source_dir}" -B "${application_build_dir}"
	cmake --build "${application_build_dir}"
	west spdx -d "${application_build_dir}" --spdx-dir "${spdx_dir}" \
		--analyze-includes
}

mcuboot_public_key_fingerprint() {
	local signing_key="$1"

	command -v openssl >/dev/null 2>&1 || {
		echo "[ERR] openssl is required to verify the MCUboot signing identity." >&2
		return 1
	}
	openssl pkey -in "${signing_key}" -pubout -outform DER 2>/dev/null |
		sha256sum | awk '{print $1}'
}

select_signing_pristine_policy() {
	local build_dir="$1"
	local marker="${build_dir}/.otafleet-mcuboot-public-key.sha256"
	local current_fingerprint
	local cached_fingerprint=""

	current_fingerprint="$(mcuboot_public_key_fingerprint "${SIGNING_KEY}")"
	[ -n "${current_fingerprint}" ] || {
		echo "[ERR] Unable to derive the MCUboot public-key fingerprint." >&2
		return 1
	}
	if [ -r "${marker}" ]; then
		read -r cached_fingerprint <"${marker}" || true
	fi
	if [ -d "${build_dir}" ] && [ "${cached_fingerprint}" != "${current_fingerprint}" ]; then
		echo "[INFO] MCUboot signing identity changed or is untracked; forcing a pristine build." >&2
		printf '%s\n' always
		return 0
	fi
	printf '%s\n' "${PRISTINE_POLICY}"
}

persist_signing_identity_marker() {
	local build_dir="$1"
	local marker="${build_dir}/.otafleet-mcuboot-public-key.sha256"
	local current_fingerprint

	current_fingerprint="$(mcuboot_public_key_fingerprint "${SIGNING_KEY}")"
	[ -n "${current_fingerprint}" ] || {
		echo "[ERR] Unable to derive the MCUboot public-key fingerprint." >&2
		return 1
	}
	printf '%s\n' "${current_fingerprint}" >"${marker}"
}
