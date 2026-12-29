/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wifi_config.h>
#include <network/ota_wifi_setup.h>
#include <ota_wifi_remote.h>
#include <errno.h>
#include <string.h>
#include <mbedtls/platform_util.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/mgmt/mcumgr/transport/smp.h>
#include <mgmt/mcumgr/util/zcbor_bulk.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>

/* Private protocol identifier, not a board/device/network identifier. */
#define OTAFLEET_WIFI_MGMT_GROUP 80U

BUILD_ASSERT(CONFIG_MCUMGR_TRANSPORT_WORKQUEUE_STACK_SIZE >= 24576,
	     "Wi-Fi credential writes require the protected-storage call stack budget");

static bool local_uart(const struct smp_streamer *ctxt)
{
	struct smp_transport *uart = smp_client_transport_get(SMP_SERIAL_TRANSPORT);

	return uart != NULL && ctxt->smpt == uart;
}

static int status_read(struct smp_streamer *ctxt)
{
	struct otafleet_wifi_profile active = {0};
	uint32_t revision = 0U, phase = 0U;
	zcbor_state_t *zse = ctxt->writer->zs;
	int result;
	bool ok;

	if (!local_uart(ctxt)) {
		return MGMT_ERR_EACCESSDENIED;
	}
	result = otafleet_wifi_runtime_status(&revision, &phase, &active);
	ok = zcbor_tstr_put_lit(zse, "result") && zcbor_int32_put(zse, result);
	if (result == 0) {
		ok = ok && zcbor_tstr_put_lit(zse, "schema") && zcbor_uint32_put(zse, 1U) &&
		     zcbor_tstr_put_lit(zse, "revision") && zcbor_uint32_put(zse, revision) &&
		     zcbor_tstr_put_lit(zse, "phase") && zcbor_uint32_put(zse, phase) &&
		     zcbor_tstr_put_lit(zse, "ssid") &&
		     zcbor_tstr_encode_ptr(zse, active.ssid, strlen(active.ssid)) &&
		     zcbor_tstr_put_lit(zse, "dns") &&
		     zcbor_tstr_encode_ptr(zse, active.dns, strlen(active.dns)) &&
		     zcbor_tstr_put_lit(zse, "dns_fallback") &&
		     zcbor_tstr_encode_ptr(zse, active.dns_fallback, strlen(active.dns_fallback)) &&
		     zcbor_tstr_put_lit(zse, "trial_seconds") &&
		     zcbor_uint32_put(zse, CONFIG_OTAFLEET_WIFI_CONFIG_TRIAL_SECONDS);
	}
	struct otafleet_wifi_sync_diagnostics diag;
	otafleet_wifi_remote_diagnostics_read(&diag);
	ok = ok && zcbor_tstr_put_lit(zse, "sync_stage") && zcbor_uint32_put(zse, diag.stage) &&
	     zcbor_tstr_put_lit(zse, "sync_result") && zcbor_int32_put(zse, diag.result) &&
	     zcbor_tstr_put_lit(zse, "sync_http_status") &&
	     zcbor_uint32_put(zse, diag.http_status) &&
	     zcbor_tstr_put_lit(zse, "sync_elapsed_ms") && zcbor_uint32_put(zse, diag.elapsed_ms) &&
	     zcbor_tstr_put_lit(zse, "sync_attempts") && zcbor_uint32_put(zse, diag.attempts) &&
	     zcbor_tstr_put_lit(zse, "sync_successes") && zcbor_uint32_put(zse, diag.successes);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

static bool copy_text(char *destination, size_t capacity, struct zcbor_string source)
{
	if (source.len >= capacity ||
	    (source.len > 0U && memchr(source.value, '\0', source.len) != NULL)) {
		return false;
	}
	if (source.len > 0U) {
		memcpy(destination, source.value, source.len);
	}
	destination[source.len] = '\0';
	return true;
}

static int config_write(struct smp_streamer *ctxt)
{
	struct otafleet_wifi_profile profile = {0};
	struct zcbor_string ssid = {0}, psk = {0}, dns = {0}, fallback = {0};
	uint32_t revision = 0U;
	size_t decoded;
	int result;
	bool ok;
	zcbor_state_t *zse = ctxt->writer->zs;
	struct zcbor_map_decode_key_val fields[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("revision", zcbor_uint32_decode, &revision),
		ZCBOR_MAP_DECODE_KEY_DECODER("ssid", zcbor_tstr_decode, &ssid),
		ZCBOR_MAP_DECODE_KEY_DECODER("psk", zcbor_bstr_decode, &psk),
		ZCBOR_MAP_DECODE_KEY_DECODER("dns", zcbor_tstr_decode, &dns),
		ZCBOR_MAP_DECODE_KEY_DECODER("dns_fallback", zcbor_tstr_decode, &fallback),
	};

	if (!local_uart(ctxt)) {
		return MGMT_ERR_EACCESSDENIED;
	}
	ok = zcbor_map_decode_bulk(ctxt->reader->zs, fields, ARRAY_SIZE(fields), &decoded) == 0;
	/* Every field is explicit: empty DNS means use DHCP, never a site default. */
	for (size_t i = 0U; ok && i < ARRAY_SIZE(fields); ++i) {
		ok = fields[i].found;
	}
	if (!ok || psk.len < 8U || psk.len > sizeof(profile.psk) ||
	    !copy_text(profile.ssid, sizeof(profile.ssid), ssid) ||
	    !copy_text(profile.dns, sizeof(profile.dns), dns) ||
	    !copy_text(profile.dns_fallback, sizeof(profile.dns_fallback), fallback)) {
		return MGMT_ERR_EINVAL;
	}
	memcpy(profile.psk, psk.value, psk.len);
	profile.psk_length = (uint8_t)psk.len;
	result = otafleet_wifi_runtime_stage(&profile, revision);
	mbedtls_platform_zeroize(&profile, sizeof(profile));
	/* The decoded bstr is borrowed from zcbor; only our private copy is writable. */
	ok = zcbor_tstr_put_lit(zse, "result") && zcbor_int32_put(zse, result);
	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}

#if defined(CONFIG_OTAFLEET_WIFI_SOFTAP_SETUP)
static int setup_write(struct smp_streamer *ctxt)
{
	struct zcbor_string session = {0}, data = {0};
	uint32_t offset = 0, next = 0;
	size_t decoded;
	struct zcbor_map_decode_key_val fields[] = {
		ZCBOR_MAP_DECODE_KEY_DECODER("offset", zcbor_uint32_decode, &offset),
		ZCBOR_MAP_DECODE_KEY_DECODER("session", zcbor_bstr_decode, &session),
		ZCBOR_MAP_DECODE_KEY_DECODER("data", zcbor_bstr_decode, &data),
	};
	if (!local_uart(ctxt)) {
		return MGMT_ERR_EACCESSDENIED;
	}
	if (zcbor_map_decode_bulk(ctxt->reader->zs, fields, ARRAY_SIZE(fields), &decoded) ||
	    !fields[0].found || !fields[1].found || !fields[2].found || session.len != 16) {
		return MGMT_ERR_EINVAL;
	}
	int result = otafleet_wifi_setup_upload(offset, session.value, data.value, data.len, &next);
	/* The upload owns its copy; the decoded bstr remains zcbor-owned. */
	zcbor_state_t *out = ctxt->writer->zs;
	return zcbor_tstr_put_lit(out, "result") && zcbor_int32_put(out, result) &&
			       zcbor_tstr_put_lit(out, "next_offset") && zcbor_uint32_put(out, next)
		       ? MGMT_ERR_EOK
		       : MGMT_ERR_EMSGSIZE;
}
#endif

static const struct mgmt_handler handlers[] = {
	[0] = {.mh_read = status_read, .mh_write = config_write},
#if defined(CONFIG_OTAFLEET_WIFI_SOFTAP_SETUP)
	[1] = {.mh_write = setup_write},
#endif
};
static struct mgmt_group group = {
	.mg_handlers = handlers,
	.mg_handlers_count = ARRAY_SIZE(handlers),
	.mg_group_id = OTAFLEET_WIFI_MGMT_GROUP,
};

static void register_group(void)
{
	mgmt_register_group(&group);
}
MCUMGR_HANDLER_DEFINE(otafleet_wifi_config, register_group);
