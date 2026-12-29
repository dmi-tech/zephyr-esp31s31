#!/usr/bin/env bash
echo "Archived ESP32-S3 entry point. Select a DMIS31 profile with scripts/build_target.sh." >&2
exit 2

set -euo pipefail

BUILD_DIR_INPUT=${1:?ESP32-S3 sysbuild directory is required}
APPLICATION=${2:-agent}
BUILD_DIR=$(cd "${BUILD_DIR_INPUT}" && pwd)
PROJECT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
ESPTOOL=${ESP32_ESPTOOL:-$(command -v esptool.py || command -v esptool || true)}
SERIAL_PORT=${ESP32_SERIAL_PORT:-${3:-}}
FLASH_SSH_HOST=${ESP32_FLASH_SSH_HOST:-}
BAUD=${ESP32_FLASH_BAUD:-460800}
ERASE_ALL=${OTAFLEET_FACTORY_RESET_PROTECTED_STORAGE:-0}
VALIDATE_ONLY=${OTAFLEET_ESP32_VALIDATE_ONLY:-0}
VERIFY_KEY=${OTAFLEET_MCUBOOT_VERIFY_KEY:-${ESP32S3_MCUBOOT_KEY_FILE:-}}
IMGTOOL=${IMGTOOL:-$(command -v imgtool || true)}
LKG_BIN=${OTAFLEET_FACTORY_LKG_IMAGE:-}
VAULT_BIN=${OTAFLEET_FACTORY_VAULT_IMAGE:-}
JOURNAL_TOOL=${PROJECT_DIR}/scripts/generate_factory_rollback_journal.py

BOOT_OFFSET=0x000000
APP_OFFSET=0x020000
LKG_OFFSET=0x4e0000
VAULT_OFFSET=0x9a0000
JOURNAL_A_OFFSET=0xfdd000
JOURNAL_B_OFFSET=0xfde000
BOOT_CAPACITY=$((0x010000))
APP_CAPACITY=$((0x4c0000))
MCUBOOT_TRAILER_MAGIC_HEX=77c295f360d2ef7f3552500f2cb67980
BOOT_BIN=${BUILD_DIR}/mcuboot/zephyr/zephyr.bin

case "${APPLICATION}" in
agent)
	APP_BUILD_NAME=device_runtime
	;;
provisioner)
	APP_BUILD_NAME=provisioner
	;;
*)
	echo "[ERR] unsupported ESP32-S3 sysbuild application: ${APPLICATION}" >&2
	exit 2
	;;
esac
APP_BIN=${BUILD_DIR}/${APP_BUILD_NAME}/zephyr/zephyr.signed.confirmed.bin

case "${BAUD}" in
''|*[!0-9]*)
	echo "[ERR] ESP32_FLASH_BAUD must be a positive integer." >&2
	exit 2
	;;
esac
[[ ${BAUD} -ge 115200 && ${BAUD} -le 2000000 ]] || {
	echo "[ERR] ESP32_FLASH_BAUD must be between 115200 and 2000000." >&2
	exit 2
}
case "${ERASE_ALL}" in
0|1) ;;
*)
	echo "[ERR] OTAFLEET_FACTORY_RESET_PROTECTED_STORAGE must be 0 or 1." >&2
	exit 2
	;;
esac
case "${VALIDATE_ONLY}" in
0|1) ;;
*)
	echo "[ERR] OTAFLEET_ESP32_VALIDATE_ONLY must be 0 or 1." >&2
	exit 2
	;;
esac

if [[ -n "${FLASH_SSH_HOST}" ]]; then
	[[ "${FLASH_SSH_HOST}" =~ ^[A-Za-z0-9._@:-]+$ ]] || {
		echo "[ERR] ESP32_FLASH_SSH_HOST contains unsafe characters." >&2
		exit 2
	}
	for dependency in ssh scp; do
		command -v "${dependency}" >/dev/null 2>&1 || {
			echo "[ERR] ${dependency} is required for remote ESP32-S3 flashing." >&2
			exit 1
		}
	done
else
	[[ -x "${ESPTOOL}" || -f "${ESPTOOL}" ]] || {
		echo "[ERR] esptool.py is unavailable." >&2
		exit 1
	}
fi
[[ -r "${BOOT_BIN}" ]] || {
	echo "[ERR] ESP32-S3 MCUboot image is unavailable: ${BOOT_BIN}" >&2
	exit 1
}
[[ -r "${APP_BIN}" ]] || {
	echo "[ERR] ESP32-S3 confirmed image is unavailable: ${APP_BIN}" >&2
	exit 1
}
[[ $(stat -c '%s' "${BOOT_BIN}") -le ${BOOT_CAPACITY} ]] || {
	echo "[ERR] ESP32-S3 MCUboot image exceeds its 64 KiB partition." >&2
	exit 1
}
[[ $(stat -c '%s' "${APP_BIN}") -le ${APP_CAPACITY} ]] || {
	echo "[ERR] ESP32-S3 confirmed image exceeds its primary slot." >&2
	exit 1
}
[[ -n "${IMGTOOL}" && -r "${VERIFY_KEY}" ]] || {
	echo "[ERR] imgtool and OTAFLEET_MCUBOOT_VERIFY_KEY (or ESP32S3_MCUBOOT_KEY_FILE) are required." >&2
	exit 1
}
"${IMGTOOL}" verify -k "${VERIFY_KEY}" "${APP_BIN}" >/dev/null

JOURNAL_BIN=""
LOCAL_JOURNAL_BIN=""
if [[ "${APPLICATION}" == agent ]]; then
	[[ -n "${LKG_BIN}" && -r "${LKG_BIN}" ]] || {
		echo "[ERR] Set OTAFLEET_FACTORY_LKG_IMAGE to a distinct signed last-known-good image." >&2
		exit 1
	}
	[[ -n "${VAULT_BIN}" && -r "${VAULT_BIN}" ]] || {
		echo "[ERR] Set OTAFLEET_FACTORY_VAULT_IMAGE to a distinct signed maintenance recovery image." >&2
		exit 1
	}
	for recovery_image in "${LKG_BIN}" "${VAULT_BIN}"; do
		[[ $(stat -c '%s' "${recovery_image}") -le ${APP_CAPACITY} ]] || {
			echo "[ERR] ESP32-S3 recovery image exceeds its slot: ${recovery_image}" >&2
			exit 1
		}
		recovery_trailer=$(tail -c 16 "${recovery_image}" | od -An -tx1 | tr -d ' \n')
		[[ "${recovery_trailer}" != "${MCUBOOT_TRAILER_MAGIC_HEX}" ]] || {
			echo "[ERR] Recovery input contains a confirmed MCUboot trailer; use zephyr.signed.bin: ${recovery_image}" >&2
			exit 2
		}
	done
	"${IMGTOOL}" verify -k "${VERIFY_KEY}" "${LKG_BIN}" >/dev/null
	"${IMGTOOL}" verify -k "${VERIFY_KEY}" "${VAULT_BIN}" >/dev/null
	JOURNAL_BIN=$(mktemp /dev/shm/otafleet-esp32s3-rollback-journal.XXXXXX)
	LOCAL_JOURNAL_BIN=${JOURNAL_BIN}
	python3 "${JOURNAL_TOOL}" --active "${APP_BIN}" --lkg "${LKG_BIN}" --vault "${VAULT_BIN}" \
		--output "${JOURNAL_BIN}"
fi

if [[ ${VALIDATE_ONLY} -eq 1 ]]; then
	if [[ -n "${LOCAL_JOURNAL_BIN}" && "${LOCAL_JOURNAL_BIN}" == /dev/shm/otafleet-esp32s3-rollback-journal.* ]]; then
		rm -f -- "${LOCAL_JOURNAL_BIN}"
	fi
	echo "[OK] ESP32-S3 ${APPLICATION} images and recovery contract validated; hardware untouched."
	exit 0
fi

if [[ -z "${SERIAL_PORT}" ]]; then
	if [[ -n "${FLASH_SSH_HOST}" ]]; then
		mapfile -t candidates < <(
			ssh -o BatchMode=yes -o ConnectTimeout=10 "${FLASH_SSH_HOST}" \
				"find /dev/serial/by-id -maxdepth 1 -type l -iname '*Espressif*' -print 2>/dev/null | sort"
		)
	else
		mapfile -t candidates < <(
			find /dev/serial/by-id -maxdepth 1 -type l -iname '*Espressif*' -print 2>/dev/null | sort
		)
	fi
	[[ ${#candidates[@]} -eq 1 ]] || {
		echo "[ERR] set ESP32_SERIAL_PORT because exactly one Espressif serial device was not found." >&2
		exit 1
	}
	SERIAL_PORT=${candidates[0]}
fi
[[ "${SERIAL_PORT}" =~ ^/dev/(serial/by-id/[A-Za-z0-9._:+-]+|ttyACM[0-9]+|ttyUSB[0-9]+)$ ]] || {
	echo "[ERR] ESP32-S3 serial path is outside the allowed device namespace." >&2
	exit 2
}

remote_dir=""
remote_exec() {
	local command_text
	printf -v command_text '%q ' "$@"
	ssh -o BatchMode=yes -o ConnectTimeout=10 "${FLASH_SSH_HOST}" "${command_text}"
}
cleanup_remote() {
	if [[ -n "${remote_dir}" ]]; then
		remote_exec rm -rf -- "${remote_dir}" >/dev/null 2>&1 || true
	fi
	if [[ -n "${LOCAL_JOURNAL_BIN}" && "${LOCAL_JOURNAL_BIN}" == /dev/shm/otafleet-esp32s3-rollback-journal.* ]]; then
		rm -f -- "${LOCAL_JOURNAL_BIN}"
	fi
}
trap cleanup_remote EXIT HUP INT TERM

if [[ -n "${FLASH_SSH_HOST}" ]]; then
	remote_exec test -e "${SERIAL_PORT}" || {
		echo "[ERR] remote ESP32-S3 serial device is unavailable: ${SERIAL_PORT}" >&2
		exit 1
	}
	remote_esptool=$(ssh -o BatchMode=yes -o ConnectTimeout=10 "${FLASH_SSH_HOST}" \
		'command -v esptool.py || command -v esptool || true')
	[[ "${remote_esptool}" =~ ^/[A-Za-z0-9._/+:-]+$ ]] || {
		echo "[ERR] esptool.py is unavailable on ${FLASH_SSH_HOST}." >&2
		exit 1
	}
	remote_dir=$(ssh -o BatchMode=yes -o ConnectTimeout=10 "${FLASH_SSH_HOST}" \
		'mktemp -d /dev/shm/otafleet-esp32s3-flash.XXXXXX')
	[[ "${remote_dir}" =~ ^/dev/shm/otafleet-esp32s3-flash\.[A-Za-z0-9]+$ ]] || {
		echo "[ERR] remote flash work directory is invalid." >&2
		exit 1
	}
	scp -q -o BatchMode=yes -o ConnectTimeout=10 \
		"${BOOT_BIN}" "${FLASH_SSH_HOST}:${remote_dir}/mcuboot.bin"
	scp -q -o BatchMode=yes -o ConnectTimeout=10 \
		"${APP_BIN}" "${FLASH_SSH_HOST}:${remote_dir}/application.bin"
	if [[ "${APPLICATION}" == agent ]]; then
		scp -q -o BatchMode=yes -o ConnectTimeout=10 \
			"${LKG_BIN}" "${FLASH_SSH_HOST}:${remote_dir}/lkg.bin"
		scp -q -o BatchMode=yes -o ConnectTimeout=10 \
			"${VAULT_BIN}" "${FLASH_SSH_HOST}:${remote_dir}/vault.bin"
		scp -q -o BatchMode=yes -o ConnectTimeout=10 \
			"${JOURNAL_BIN}" "${FLASH_SSH_HOST}:${remote_dir}/journal.bin"
		LKG_BIN=${remote_dir}/lkg.bin
		VAULT_BIN=${remote_dir}/vault.bin
		JOURNAL_BIN=${remote_dir}/journal.bin
	fi
	BOOT_BIN=${remote_dir}/mcuboot.bin
	APP_BIN=${remote_dir}/application.bin
	esptool_command=(
		"${remote_esptool}" --chip esp32s3 --port "${SERIAL_PORT}" --baud "${BAUD}"
	)
	esptool_run() { remote_exec "$@"; }
else
	[[ -e "${SERIAL_PORT}" ]] || {
		echo "[ERR] ESP32-S3 serial device is unavailable: ${SERIAL_PORT}" >&2
		exit 1
	}
	esptool_command=(
		"${ESPTOOL}" --chip esp32s3 --port "${SERIAL_PORT}" --baud "${BAUD}"
	)
	esptool_run() { "$@"; }
fi

# Identify the exact chip before any erase or write. esptool exits non-zero for
# another target, a stale tty path, or a board that did not enter its ROM loader.
esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset chip_id

if [[ ${ERASE_ALL} -eq 1 ]]; then
	esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset erase_flash
fi

if [[ "${APPLICATION}" == agent ]]; then
	# Recovery partitions remain inert until the rollback guard explicitly arms
	# one. Erasing each complete partition prevents a trailer from an older,
	# longer file from surviving beyond the new unconfirmed signed image.
	esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset \
		erase_region "${LKG_OFFSET}" "${APP_CAPACITY}"
	esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset \
		erase_region "${VAULT_OFFSET}" "${APP_CAPACITY}"
	esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset write_flash \
		--flash_mode dio --flash_freq 40m --flash_size 16MB \
		"${BOOT_OFFSET}" "${BOOT_BIN}" "${APP_OFFSET}" "${APP_BIN}" \
		"${LKG_OFFSET}" "${LKG_BIN}" "${VAULT_OFFSET}" "${VAULT_BIN}" \
		"${JOURNAL_A_OFFSET}" "${JOURNAL_BIN}" \
		"${JOURNAL_B_OFFSET}" "${JOURNAL_BIN}"
	# Native USB Serial/JTAG can retain the ROM download strap across its own
	# RTS reset. A watchdog reset re-samples GPIO0 and starts the flashed app.
	esptool_run "${esptool_command[@]}" --before default_reset --after watchdog-reset verify_flash \
		"${BOOT_OFFSET}" "${BOOT_BIN}" "${APP_OFFSET}" "${APP_BIN}" \
		"${LKG_OFFSET}" "${LKG_BIN}" "${VAULT_OFFSET}" "${VAULT_BIN}" \
		"${JOURNAL_A_OFFSET}" "${JOURNAL_BIN}" \
		"${JOURNAL_B_OFFSET}" "${JOURNAL_BIN}"
else
	esptool_run "${esptool_command[@]}" --before default_reset --after hard_reset write_flash \
		--flash_mode dio --flash_freq 40m --flash_size 16MB \
		"${BOOT_OFFSET}" "${BOOT_BIN}" "${APP_OFFSET}" "${APP_BIN}"
	esptool_run "${esptool_command[@]}" --before default_reset --after watchdog-reset verify_flash \
		"${BOOT_OFFSET}" "${BOOT_BIN}" "${APP_OFFSET}" "${APP_BIN}"
fi

if [[ -n "${FLASH_SSH_HOST}" ]]; then
	echo "[OK] ESP32-S3 ${APPLICATION} flashed and read-back verified through ${FLASH_SSH_HOST}:${SERIAL_PORT}."
else
	echo "[OK] ESP32-S3 ${APPLICATION} flashed and read-back verified on ${SERIAL_PORT}."
fi
