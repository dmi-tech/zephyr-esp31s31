#!/usr/bin/env bash
echo "Archived ESP32-S3 entry point. Select a DMIS31 profile with scripts/build_target.sh." >&2
exit 2

set -Eeuo pipefail

# Provision exactly one physical ESP32-S3. Automatic serial selection is
# deliberately forbidden at this authority boundary.
: "${ESP32_SERIAL_PORT:?set the exact ESP32-S3 serial path}"
[[ "${ESP32_SERIAL_PORT}" =~ ^/dev/(serial/by-id/[A-Za-z0-9._:+-]+|ttyACM[0-9]+|ttyUSB[0-9]+)$ ]] || {
	echo "ESP32_SERIAL_PORT must be an exact /dev/serial/by-id, ttyACM or ttyUSB path" >&2
	exit 2
}
[[ "${OTAFLEET_FACTORY_RESET_PROTECTED_STORAGE:-0}" == 0 ]] || {
	echo "Protected-storage erase is forbidden during identity provisioning" >&2
	exit 2
}

PROJECT_DIR=$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
WEST_WORKSPACE=$(CDPATH= cd -- "${PROJECT_DIR}/.." && pwd)
# Factory provisioning must use the board-owned pinned tools, not arbitrary
# Ninja/CMake binaries on the provisioning station. An explicitly prepared
# alternate toolchain remains available for an isolated factory environment.
TOOLCHAIN_BIN=${OTAFLEET_TOOLCHAIN_BIN:-${WEST_WORKSPACE}/.venv/bin}
if [[ -d "${TOOLCHAIN_BIN}" ]]; then
	PATH="${TOOLCHAIN_BIN}:${PATH}"
fi
: "${OTAFLEET_EXECUTOR_ID:?set the Registry Executor UUID}"
: "${OTAFLEET_TENANT_ID:?set the tenant UUID}"
: "${OTAFLEET_SERVER_CA_FILE:?set the CA PEM that validates the control server hostname}"
: "${OTAFLEET_CLIENT_CA_FILE:?set the CA PEM that issued the device mTLS certificate}"
: "${OTAFLEET_RELAY_CA_FILE:?set the public relay CA PEM}"
: "${OTAFLEET_ARTIFACT_CA_FILE:?set the selected artifact origin CA PEM}"
: "${OTAFLEET_CLIENT_CERT_FILE:?set the per-device mTLS certificate PEM}"
: "${OTAFLEET_CLIENT_KEY_FILE:?set the per-device owner-only mTLS key PEM}"
: "${OTAFLEET_COMMAND_PUBLIC_KEY_BASE64:?set the 32-byte Ed25519 command public key}"
: "${OTAFLEET_COMMAND_KEY_NAME:?set the command signing key name}"
: "${OTAFLEET_COMMAND_KEY_VERSION:?set the command signing key version}"
: "${ESP32S3_MCUBOOT_KEY_FILE:?set the production ESP32-S3 MCUboot RSA-2048 key}"
: "${OTAFLEET_WIFI_SSID:?set the factory Wi-Fi SSID}"
: "${OTAFLEET_WIFI_PSK_FILE:?set an owner-only file containing the factory Wi-Fi PSK}"
FLASH_SSH_HOST=${ESP32_FLASH_SSH_HOST:-}
if [[ -n "${FLASH_SSH_HOST}" ]]; then
	[[ "${FLASH_SSH_HOST}" =~ ^[A-Za-z0-9._@:-]+$ ]] || {
		echo "ESP32_FLASH_SSH_HOST contains unsafe characters" >&2
		exit 2
	}
	command -v ssh >/dev/null 2>&1 || {
		echo "ssh is required for remote ESP32-S3 provisioning" >&2
		exit 2
	}
fi

CONTROL_HOST=${OTAFLEET_CONTROL_HOST:-}
CONTROL_RELAY_HOST=${OTAFLEET_CONTROL_RELAY_HOST:-}
SITE_CATALOG_FILE=${OTAFLEET_SITE_CATALOG_FILE:-${PROJECT_DIR}/config/site-catalog.json}
SITE_PROFILE=${OTAFLEET_SITE_PROFILE:-}
ARTIFACT_HOST=${OTAFLEET_ARTIFACT_HOST:-}
TIME_HOST=${OTAFLEET_TIME_HOST:-}
endpoint_override=0
for endpoint in "${CONTROL_HOST}" "${CONTROL_RELAY_HOST}" "${ARTIFACT_HOST}" "${TIME_HOST}"; do
	[[ -z "${endpoint}" ]] || endpoint_override=1
done
if [[ -n "${SITE_PROFILE}" && ${endpoint_override} -eq 1 ]]; then
	echo "set OTAFLEET_SITE_PROFILE or explicit endpoint variables, not both" >&2
	exit 2
fi
if [[ ${endpoint_override} -eq 1 ]]; then
	[[ -n "${CONTROL_HOST}" && -n "${ARTIFACT_HOST}" && -n "${TIME_HOST}" ]] || {
		echo "explicit endpoint mode requires CONTROL_HOST, ARTIFACT_HOST and TIME_HOST" >&2
		exit 2
	}
else
	site_args=(--catalog "${SITE_CATALOG_FILE}")
	if [[ -n "${SITE_PROFILE}" ]]; then
		site_args+=(--site "${SITE_PROFILE}")
	fi
	ARTIFACT_HOST=$(python3 "${PROJECT_DIR}/scripts/site_catalog.py" "${site_args[@]}")
	CONTROL_HOST=$(python3 "${PROJECT_DIR}/scripts/site_catalog.py" \
		"${site_args[@]}" --field control_host)
	CONTROL_RELAY_HOST=$(python3 "${PROJECT_DIR}/scripts/site_catalog.py" \
		"${site_args[@]}" --field control_relay_host)
	TIME_HOST=$(python3 "${PROJECT_DIR}/scripts/site_catalog.py" \
		"${site_args[@]}" --field time_host)
fi
DNS_OVERRIDE=${OTAFLEET_DNS_OVERRIDE:-}
DNS_FALLBACK=${OTAFLEET_DNS_FALLBACK:-}
NETWORK_RECOVERY_ENABLED=${OTAFLEET_NETWORK_RECOVERY_ENABLED:-0}
ESP32S3_PROFILE=${ESP32S3_PROFILE:-base-ota}
case "${ESP32S3_PROFILE}" in
''|*[!a-z0-9-]*|-*|*-)
	echo "invalid ESP32S3_PROFILE: ${ESP32S3_PROFILE}" >&2
	exit 2
	;;
esac
case "${NETWORK_RECOVERY_ENABLED}" in
0|1) ;;
*) echo "OTAFLEET_NETWORK_RECOVERY_ENABLED must be 0 or 1" >&2; exit 2 ;;
esac

PRODUCTION_BUILD_DIR=${OTAFLEET_PRODUCTION_BUILD_DIR:-${PROJECT_DIR}/build/esp32s3/direct-wifi/${ESP32S3_PROFILE}}
PRODUCTION_IMAGE=${PRODUCTION_BUILD_DIR}/device_runtime/zephyr/zephyr.signed.confirmed.bin
PRODUCTION_BOOTLOADER=${PRODUCTION_BUILD_DIR}/mcuboot/zephyr/zephyr.bin
PRODUCTION_KEY_MARKER=${PRODUCTION_BUILD_DIR}/.otafleet-mcuboot-public-key.sha256
for file in "${OTAFLEET_SERVER_CA_FILE}" "${OTAFLEET_CLIENT_CA_FILE}" \
	"${OTAFLEET_RELAY_CA_FILE}" \
    "${OTAFLEET_ARTIFACT_CA_FILE}" "${OTAFLEET_CLIENT_CERT_FILE}" \
	"${OTAFLEET_CLIENT_KEY_FILE}" "${OTAFLEET_WIFI_PSK_FILE}" \
	"${ESP32S3_MCUBOOT_KEY_FILE}" "${PRODUCTION_IMAGE}" \
	"${PRODUCTION_BOOTLOADER}" "${PRODUCTION_KEY_MARKER}"; do
	[[ -f "${file}" && -r "${file}" ]] || {
		echo "required input is not readable: ${file}" >&2
		exit 2
	}
done
for secret_file in "${OTAFLEET_CLIENT_KEY_FILE}" "${OTAFLEET_WIFI_PSK_FILE}"; do
	[[ $(stat -c '%a' "${secret_file}") =~ ^[46]00$ ]] || {
		echo "secret input must be owner-only: ${secret_file}" >&2
		exit 2
	}
done

verify_endpoint_tls() {
	local role=$1 host=$2 ca_file=$3
	shift 3
	if ! python3 "${PROJECT_DIR}/scripts/verify_endpoint_tls.py" \
		--host "${host}" --ca-file "${ca_file}" \
		--timeout-seconds "${OTAFLEET_ENDPOINT_TLS_TIMEOUT_SECONDS:-10}" "$@"; then
		echo "${role} endpoint TLS preflight failed; refusing to flash a board" >&2
		exit 2
	fi
}

# The selected CA bundle is the only trust source.  This catches a client
# issuer accidentally supplied as server trust before any build or flash.
verify_endpoint_tls control "${CONTROL_HOST}" "${OTAFLEET_SERVER_CA_FILE}" \
	--client-certificate "${OTAFLEET_CLIENT_CERT_FILE}" \
	--client-key "${OTAFLEET_CLIENT_KEY_FILE}"
if [[ -n "${CONTROL_RELAY_HOST}" ]]; then
	verify_endpoint_tls relay "${CONTROL_RELAY_HOST}" "${OTAFLEET_RELAY_CA_FILE}"
fi
verify_endpoint_tls artifact "${ARTIFACT_HOST}" "${OTAFLEET_ARTIFACT_CA_FILE}"

expected_key_fingerprint=$(openssl pkey -in "${ESP32S3_MCUBOOT_KEY_FILE}" \
	-pubout -outform DER 2>/dev/null | sha256sum | awk '{print $1}')
read -r production_key_fingerprint <"${PRODUCTION_KEY_MARKER}"
[[ -n "${expected_key_fingerprint}" && \
	"${production_key_fingerprint}" == "${expected_key_fingerprint}" ]] || {
	echo "production ESP32-S3 build does not match the configured MCUboot signing key" >&2
	exit 2
}

# Validate active/LKG/vault signatures and partition constraints before a
# temporary image can alter protected identity storage or touch the target.
OTAFLEET_ESP32_VALIDATE_ONLY=1 \
	"${PROJECT_DIR}/scripts/flash_esp32s3_sysbuild.sh" \
	"${PRODUCTION_BUILD_DIR}" agent "${ESP32_SERIAL_PORT}"

work_dir=$(mktemp -d /dev/shm/otafleet-esp32s3-provision.XXXXXX)
bundle_dir=${work_dir}/bundle
build_dir=${work_dir}/build
mkdir -m 0700 "${bundle_dir}"
provisioner_flashed=0
finalized=0

flash_production() {
	"${PROJECT_DIR}/scripts/flash_esp32s3_sysbuild.sh" \
		"${PRODUCTION_BUILD_DIR}" agent "${ESP32_SERIAL_PORT}"
}

cleanup() {
	local status=$?
	if [[ ${provisioner_flashed} -eq 1 && ${finalized} -eq 0 ]]; then
		echo "[WARN] Provisioning did not finish; restoring the confirmed production image." >&2
		if ! flash_production; then
			echo "[ERR] Automatic ESP32-S3 production-image restore failed; manual recovery is required." >&2
			status=1
		fi
	fi
	case "${work_dir}" in
	/dev/shm/otafleet-esp32s3-provision.*)
		find "${work_dir}" -type f -exec shred -u -- {} + 2>/dev/null || true
		rm -rf -- "${work_dir}"
		;;
	esac
	exit "${status}"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

recovery_args=()
if [[ ${NETWORK_RECOVERY_ENABLED} -eq 1 ]]; then
	: "${OTAFLEET_RECOVERY_ALLOWED_CIDR:?set the Gateway/management VLAN CIDR}"
	: "${OTAFLEET_RECOVERY_CLIENT_CA_FILE:?set the recovery-client CA PEM}"
	: "${OTAFLEET_RECOVERY_SERVER_CERT_FILE:?set the per-device recovery server certificate PEM}"
	: "${OTAFLEET_RECOVERY_SERVER_KEY_FILE:?set the owner-only recovery server key PEM}"
	for file in "${OTAFLEET_RECOVERY_CLIENT_CA_FILE}" \
		"${OTAFLEET_RECOVERY_SERVER_CERT_FILE}" \
		"${OTAFLEET_RECOVERY_SERVER_KEY_FILE}"; do
		[[ -f "${file}" && -r "${file}" ]] || {
			echo "required recovery input is not readable: ${file}" >&2
			exit 2
		}
	done
	[[ $(stat -c '%a' "${OTAFLEET_RECOVERY_SERVER_KEY_FILE}") =~ ^[46]00$ ]] || {
		echo "recovery server key must be owner-only" >&2
		exit 2
	}
	recovery_args=(
		--enable-network-recovery
		--recovery-port "${OTAFLEET_RECOVERY_PORT:-9443}"
		--recovery-allowed-cidr "${OTAFLEET_RECOVERY_ALLOWED_CIDR}"
		--recovery-client-ca "${OTAFLEET_RECOVERY_CLIENT_CA_FILE}"
		--recovery-server-cert "${OTAFLEET_RECOVERY_SERVER_CERT_FILE}"
		--recovery-server-key "${OTAFLEET_RECOVERY_SERVER_KEY_FILE}"
	)
fi

marker_nonce=$(openssl rand -hex 8)
cursor_args=()
if [[ -n "${OTAFLEET_INITIAL_COMMAND_CURSOR_FILE:-}" ]]; then
	cursor_args=(--initial-command-cursor-file "${OTAFLEET_INITIAL_COMMAND_CURSOR_FILE}")
fi
"${PROJECT_DIR}/scripts/render_provisioning.py" \
	--output "${bundle_dir}/otafleet_provisioning_bundle.h" \
	--marker-output "${bundle_dir}/provisioning-marker.bin" \
	--marker-nonce "${marker_nonce}" \
	--control-host "${CONTROL_HOST}" --artifact-host "${ARTIFACT_HOST}" \
	--control-relay-host "${CONTROL_RELAY_HOST}" \
	--time-host "${TIME_HOST}" --network-link wifi --network-mode dhcp \
	--wifi-ssid "${OTAFLEET_WIFI_SSID}" --wifi-psk-file "${OTAFLEET_WIFI_PSK_FILE}" \
	--dns-override "${DNS_OVERRIDE}" --dns-fallback "${DNS_FALLBACK}" \
	--tenant-id "${OTAFLEET_TENANT_ID}" --executor-id "${OTAFLEET_EXECUTOR_ID}" \
	--server-ca "${OTAFLEET_SERVER_CA_FILE}" \
	--client-ca "${OTAFLEET_CLIENT_CA_FILE}" \
	--relay-ca "${OTAFLEET_RELAY_CA_FILE}" \
	--artifact-ca "${OTAFLEET_ARTIFACT_CA_FILE}" \
	--client-cert "${OTAFLEET_CLIENT_CERT_FILE}" \
	--client-key "${OTAFLEET_CLIENT_KEY_FILE}" \
	--command-public-key-base64 "${OTAFLEET_COMMAND_PUBLIC_KEY_BASE64}" \
	--command-key-name "${OTAFLEET_COMMAND_KEY_NAME}" \
	--command-key-version "${OTAFLEET_COMMAND_KEY_VERSION}" \
	"${recovery_args[@]}" "${cursor_args[@]}"

OTAFLEET_BUILD_PRISTINE=always \
OTAFLEET_PROVISION_BUILD_DIR="${build_dir}" \
OTAFLEET_PROVISIONING_BUNDLE_DIR="${bundle_dir}" \
	"${PROJECT_DIR}/scripts/build_target.sh" esp32s3-provision

# Arm restoration before the first write. Any flash/build/UART failure after
# this point executes cleanup and restores active + LKG + vault.
provisioner_flashed=1
"${PROJECT_DIR}/scripts/flash_esp32s3_sysbuild.sh" \
	"${build_dir}" provisioner "${ESP32_SERIAL_PORT}"
if [[ -n "${FLASH_SSH_HOST}" ]]; then
	printf -v remote_wait_command '%q ' python3 - \
		--port "${ESP32_SERIAL_PORT}" --executor "${OTAFLEET_EXECUTOR_ID}" \
		--nonce "${marker_nonce}" --timeout "${OTAFLEET_PROVISION_TIMEOUT_SECONDS:-120}"
	ssh -o BatchMode=yes -o ConnectTimeout=10 "${FLASH_SSH_HOST}" \
		"${remote_wait_command}" <"${PROJECT_DIR}/scripts/wait_for_provisioning_uart.py"
else
	python3 "${PROJECT_DIR}/scripts/wait_for_provisioning_uart.py" \
		--port "${ESP32_SERIAL_PORT}" --executor "${OTAFLEET_EXECUTOR_ID}" \
		--nonce "${marker_nonce}" --timeout "${OTAFLEET_PROVISION_TIMEOUT_SECONDS:-120}"
fi

flash_production
finalized=1
echo "[OK] ESP32-S3 factory identity provisioned and production image restored"
