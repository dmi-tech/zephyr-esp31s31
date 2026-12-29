/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wifi_remote.h>
#include <ota_wifi_config.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <mbedtls/platform_util.h>
#include <zephyr/data/json.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/base64.h>

#define WIFI_SCHEMA "dmi.otafleet.wifi-control.v1"

static struct k_spinlock diagnostics_lock;
static struct otafleet_wifi_sync_diagnostics diagnostics;
static int64_t next_sync;

void otafleet_wifi_remote_diagnostics_read(struct otafleet_wifi_sync_diagnostics *output)
{
	k_spinlock_key_t key = k_spin_lock(&diagnostics_lock);
	*output = diagnostics;
	k_spin_unlock(&diagnostics_lock, key);
}

void otafleet_wifi_remote_transport_observe(enum otafleet_wifi_sync_stage stage,
					    uint32_t http_status)
{
	k_spinlock_key_t key = k_spin_lock(&diagnostics_lock);
	diagnostics.stage = stage;
	diagnostics.http_status = http_status;
	k_spin_unlock(&diagnostics_lock, key);
}

static void diagnostics_begin(void)
{
	k_spinlock_key_t key = k_spin_lock(&diagnostics_lock);
	diagnostics.stage = OTAFLEET_WIFI_SYNC_STATUS;
	diagnostics.result = -EINPROGRESS;
	diagnostics.http_status = 0U;
	diagnostics.elapsed_ms = 0U;
	if (diagnostics.attempts != UINT32_MAX) {
		++diagnostics.attempts;
	}
	k_spin_unlock(&diagnostics_lock, key);
}

static int diagnostics_finish(int result, int64_t started)
{
	uint64_t elapsed = (uint64_t)(k_uptime_get() - started);
	k_spinlock_key_t key = k_spin_lock(&diagnostics_lock);
	diagnostics.result = result;
	diagnostics.elapsed_ms = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
	if (result >= 0) {
		diagnostics.stage = OTAFLEET_WIFI_SYNC_COMPLETE;
		if (diagnostics.successes != UINT32_MAX) {
			++diagnostics.successes;
		}
	}
	k_spin_unlock(&diagnostics_lock, key);
	return result;
}

struct wifi_report {
	const char *schema;
	uint32_t revision;
	const char *phase;
	const char *transaction_id;
	const char *ssid;
	const char *dns;
	const char *dns_fallback;
	bool can_stage;
};
static const struct json_obj_descr report_fields[] = {
	JSON_OBJ_DESCR_PRIM(struct wifi_report, schema, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, revision, JSON_TOK_UINT),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, phase, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, transaction_id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, ssid, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, dns, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, dns_fallback, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_report, can_stage, JSON_TOK_TRUE),
};

struct wifi_command {
	char *schema;
	char *transaction_id;
	uint32_t expected_revision;
	char *ssid_b64;
	char *psk_b64;
	char *dns;
	char *dns_fallback;
};
static const struct json_obj_descr command_fields[] = {
	JSON_OBJ_DESCR_PRIM(struct wifi_command, schema, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, transaction_id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, expected_revision, JSON_TOK_UINT),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, ssid_b64, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, psk_b64, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, dns, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct wifi_command, dns_fallback, JSON_TOK_STRING),
};

static bool copy_dns(char *target, size_t capacity, const char *source)
{
	size_t length = strlen(source);
	if (length >= capacity) {
		return false;
	}
	memcpy(target, source, length + 1U);
	return true;
}

static int apply_response(char *response, size_t length)
{
	struct wifi_command command = {0};
	struct otafleet_wifi_profile candidate = {0};
	size_t ssid_length, psk_length;
	int result = -EINVAL;
	int64_t parsed = json_obj_parse(response, length, command_fields,
					ARRAY_SIZE(command_fields), &command);
	if (parsed != 127 || strcmp(command.schema, WIFI_SCHEMA) != 0 ||
	    command.expected_revision == UINT32_MAX || strlen(command.transaction_id) != 36U ||
	    strlen(command.ssid_b64) > 44U || strlen(command.psk_b64) > 84U) {
		goto done;
	}
	if (base64_decode((uint8_t *)candidate.ssid, sizeof(candidate.ssid) - 1U, &ssid_length,
			  (const uint8_t *)command.ssid_b64, strlen(command.ssid_b64)) != 0 ||
	    ssid_length == 0U || memchr(candidate.ssid, 0, ssid_length) != NULL ||
	    base64_decode(candidate.psk, sizeof(candidate.psk), &psk_length,
			  (const uint8_t *)command.psk_b64, strlen(command.psk_b64)) != 0 ||
	    psk_length < 8U || psk_length > 63U ||
	    !copy_dns(candidate.dns, sizeof(candidate.dns), command.dns) ||
	    !copy_dns(candidate.dns_fallback, sizeof(candidate.dns_fallback),
		      command.dns_fallback)) {
		goto done;
	}
	candidate.psk_length = (uint8_t)psk_length;
	result = otafleet_wifi_runtime_stage_transaction(&candidate, command.expected_revision,
							 command.transaction_id);
done:
	mbedtls_platform_zeroize(&candidate, sizeof(candidate));
	return result;
}

int otafleet_wifi_remote_sync(const struct otafleet_ota_provisioning *p)
{
	struct otafleet_wifi_profile active;
	char transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE];
	uint32_t revision, phase;
	char body[768], response[768];
	size_t length = 0U;
	const char *phases[] = {"stable", "staged", "trying", "reverted"};
	int result;
	if (k_uptime_get() < next_sync || !boot_is_img_confirmed()) {
		return 0;
	}
	int64_t started = k_uptime_get();
	next_sync = started + 60000;
	diagnostics_begin();
	result = otafleet_wifi_runtime_transaction_status(&revision, &phase, &active,
							  transaction_id);
	if (result != 0 || phase >= ARRAY_SIZE(phases)) {
		return diagnostics_finish(result != 0 ? result : -EINVAL, started);
	}
	struct wifi_report report = {
		.schema = WIFI_SCHEMA,
		.revision = revision,
		.phase = phases[phase],
		.transaction_id = transaction_id,
		.ssid = active.ssid,
		.dns = active.dns,
		.dns_fallback = active.dns_fallback,
		.can_stage = phase == OTAFLEET_WIFI_STABLE || phase == OTAFLEET_WIFI_REVERTED,
	};
	otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_ENCODE, 0U);
	result = json_obj_encode_buf(report_fields, ARRAY_SIZE(report_fields), &report, body,
				     sizeof(body));
	if (result == 0) {
		otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_CONNECT, 0U);
		result = otafleet_wifi_transport_sync(p, body, response, sizeof(response), &length);
	}
	if (result == 0) {
		struct otafleet_wifi_sync_diagnostics snapshot;
		otafleet_wifi_remote_diagnostics_read(&snapshot);
		otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_APPLY,
						       snapshot.http_status);
		/* Network configuration and OTA share the main idle boundary. */
		result = report.can_stage ? apply_response(response, length) : -EBUSY;
		if (result == 0) {
			result = 1;
		}
	}
	mbedtls_platform_zeroize(response, sizeof(response));
	mbedtls_platform_zeroize(body, sizeof(body));
	return diagnostics_finish(result == -ENOMSG ? 0 : result, started);
}
