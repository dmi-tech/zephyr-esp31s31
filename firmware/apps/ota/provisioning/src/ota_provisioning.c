/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_provisioning.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <psa/crypto.h>
#include <psa/internal_trusted_storage.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(ota_provisioning, LOG_LEVEL_ERR);

#define OTA_STATE_UID                       ((psa_storage_uid_t)OTAFLEET_OTA_STATE_UID)
#define OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V3 3U
#define OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V4 4U
#define OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V5 5U
#define OTAFLEET_OTA_LEGACY_CURSOR_MAX      96U
#define OTAFLEET_NETWORK_LINK_ETHERNET      "ethernet"

struct otafleet_ota_request_v3 {
	char schema[48];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char source[16];
	char correlation_id[OTAFLEET_OTA_ID_MAX];
	char idempotency_key[OTAFLEET_OTA_ID_MAX];
	char cursor[OTAFLEET_OTA_LEGACY_CURSOR_MAX];
	int64_t created_at_ms;
	int64_t expires_at_ms;
	struct otafleet_ota_route_snapshot route;
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char request_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_artifact artifact;
	char target_version[OTAFLEET_OTA_VERSION_MAX];
};

struct otafleet_ota_durable_state_v3 {
	uint32_t schema;
	uint32_t crc32;
	uint32_t phase;
	uint32_t downloaded_size;
	uint32_t next_event_sequence;
	char cursor[OTAFLEET_OTA_LEGACY_CURSOR_MAX];
	char last_transaction_id[OTAFLEET_OTA_ID_MAX];
	char last_idempotency_key[OTAFLEET_OTA_ID_MAX];
	char transaction_started_at[40];
	char event_head_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char installed_version[OTAFLEET_OTA_VERSION_MAX];
	bool confirmed_route_valid;
	struct otafleet_ota_route_snapshot confirmed_route;
	char confirmed_route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_request_v3 active_request;
	uint8_t active_signature[64];
	uint32_t active_signature_len;
};

struct otafleet_ota_request_v4 {
	char schema[48];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char source[16];
	char correlation_id[OTAFLEET_OTA_ID_MAX];
	char idempotency_key[OTAFLEET_OTA_ID_MAX];
	char cursor[OTAFLEET_OTA_CURSOR_MAX];
	int64_t created_at_ms;
	int64_t expires_at_ms;
	struct otafleet_ota_route_snapshot route;
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char request_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_artifact artifact;
	char target_version[OTAFLEET_OTA_VERSION_MAX];
};
struct otafleet_ota_durable_state_v4 {
	uint32_t schema;
	uint32_t crc32;
	uint32_t phase;
	uint32_t downloaded_size;
	uint32_t next_event_sequence;
	char cursor[OTAFLEET_OTA_CURSOR_MAX];
	char last_transaction_id[OTAFLEET_OTA_ID_MAX];
	char last_idempotency_key[OTAFLEET_OTA_ID_MAX];
	char transaction_started_at[40];
	char event_head_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char installed_version[OTAFLEET_OTA_VERSION_MAX];
	bool confirmed_route_valid;
	struct otafleet_ota_route_snapshot confirmed_route;
	char confirmed_route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_request_v4 active_request;
	uint8_t active_signature[64];
	uint32_t active_signature_len;
};

struct otafleet_ota_durable_state_v5 {
	uint32_t schema;
	uint32_t crc32;
	uint32_t phase;
	uint32_t downloaded_size;
	uint32_t next_event_sequence;
	char cursor[OTAFLEET_OTA_CURSOR_MAX];
	char last_transaction_id[OTAFLEET_OTA_ID_MAX];
	char last_idempotency_key[OTAFLEET_OTA_ID_MAX];
	char transaction_started_at[40];
	char event_head_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char pending_event_occurred_at[40];
	uint32_t pending_event_sequence;
	char installed_version[OTAFLEET_OTA_VERSION_MAX];
	bool confirmed_route_valid;
	struct otafleet_ota_route_snapshot confirmed_route;
	char confirmed_route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_request_v4 active_request;
	uint8_t active_signature[64];
	uint32_t active_signature_len;
};
BUILD_ASSERT(sizeof(struct otafleet_ota_durable_state) <= CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE,
	     "OTA durable state exceeds the protected-storage entry limit");
BUILD_ASSERT(sizeof(struct otafleet_ota_durable_state_v3) <=
		     CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE,
	     "legacy OTA durable state exceeds the protected-storage entry limit");
BUILD_ASSERT(sizeof(struct otafleet_ota_durable_state_v4) <=
		     CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE,
	     "v4 OTA durable state exceeds the protected-storage entry limit");
BUILD_ASSERT(sizeof(struct otafleet_ota_durable_state_v5) <=
		     CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE,
	     "v5 OTA durable state exceeds the protected-storage entry limit");

static struct otafleet_ota_provisioning loaded;

BUILD_ASSERT(sizeof(struct otafleet_wifi_credential_record) <=
		     CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE,
	     "Wi-Fi credential exceeds the protected-storage entry limit");
BUILD_ASSERT(sizeof(OTAFLEET_NETWORK_LINK_ETHERNET) <= sizeof(loaded.network_link),
	     "default network link exceeds the provisioning field");

static bool terminated_string(const char *value, size_t capacity)
{
	return memchr(value, '\0', capacity) != NULL;
}

static uint32_t legacy_state_crc32_v3(const struct otafleet_ota_durable_state_v3 *state)
{
	struct otafleet_ota_durable_state_v3 copy = *state;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	copy.crc32 = 0U;
	for (size_t i = 0U; i < sizeof(copy); ++i) {
		crc ^= bytes[i];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static bool legacy_state_is_valid_v3(const struct otafleet_ota_durable_state_v3 *state)
{
	return state->schema == OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V3 &&
	       state->phase <= OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT &&
	       state->next_event_sequence > 0U &&
	       terminated_string(state->cursor, sizeof(state->cursor)) &&
	       terminated_string(state->last_transaction_id, sizeof(state->last_transaction_id)) &&
	       terminated_string(state->last_idempotency_key,
				 sizeof(state->last_idempotency_key)) &&
	       terminated_string(state->transaction_started_at,
				 sizeof(state->transaction_started_at)) &&
	       terminated_string(state->event_head_sha256, sizeof(state->event_head_sha256)) &&
	       terminated_string(state->installed_version, sizeof(state->installed_version)) &&
	       terminated_string(state->confirmed_route_sha256,
				 sizeof(state->confirmed_route_sha256)) &&
	       terminated_string(state->active_request.cursor,
				 sizeof(state->active_request.cursor)) &&
	       state->active_signature_len <= sizeof(state->active_signature) &&
	       state->crc32 == legacy_state_crc32_v3(state);
}

static uint32_t legacy_state_crc32_v4(const struct otafleet_ota_durable_state_v4 *state)
{
	struct otafleet_ota_durable_state_v4 copy = *state;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	copy.crc32 = 0U;
	for (size_t i = 0U; i < sizeof(copy); ++i) {
		crc ^= bytes[i];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static bool legacy_state_is_valid_v4(const struct otafleet_ota_durable_state_v4 *state)
{
	return state->schema == OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V4 &&
	       state->phase <= OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT &&
	       state->next_event_sequence > 0U &&
	       terminated_string(state->cursor, sizeof(state->cursor)) &&
	       terminated_string(state->last_transaction_id, sizeof(state->last_transaction_id)) &&
	       terminated_string(state->last_idempotency_key,
				 sizeof(state->last_idempotency_key)) &&
	       terminated_string(state->transaction_started_at,
				 sizeof(state->transaction_started_at)) &&
	       terminated_string(state->event_head_sha256, sizeof(state->event_head_sha256)) &&
	       terminated_string(state->installed_version, sizeof(state->installed_version)) &&
	       terminated_string(state->confirmed_route_sha256,
				 sizeof(state->confirmed_route_sha256)) &&
	       terminated_string(state->active_request.cursor,
				 sizeof(state->active_request.cursor)) &&
	       state->active_signature_len <= sizeof(state->active_signature) &&
	       state->crc32 == legacy_state_crc32_v4(state);
}

static uint32_t legacy_state_crc32_v5(const struct otafleet_ota_durable_state_v5 *state)
{
	struct otafleet_ota_durable_state_v5 copy = *state;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	copy.crc32 = 0U;
	for (size_t i = 0U; i < sizeof(copy); ++i) {
		crc ^= bytes[i];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static bool legacy_state_is_valid_v5(const struct otafleet_ota_durable_state_v5 *state)
{
	return state->schema == OTAFLEET_OTA_LEGACY_STATE_SCHEMA_V5 &&
	       state->phase <= OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT &&
	       state->next_event_sequence > 0U &&
	       terminated_string(state->cursor, sizeof(state->cursor)) &&
	       terminated_string(state->last_transaction_id, sizeof(state->last_transaction_id)) &&
	       terminated_string(state->last_idempotency_key,
				 sizeof(state->last_idempotency_key)) &&
	       terminated_string(state->transaction_started_at,
				 sizeof(state->transaction_started_at)) &&
	       terminated_string(state->event_head_sha256, sizeof(state->event_head_sha256)) &&
	       terminated_string(state->pending_event_occurred_at,
				 sizeof(state->pending_event_occurred_at)) &&
	       terminated_string(state->installed_version, sizeof(state->installed_version)) &&
	       terminated_string(state->confirmed_route_sha256,
				 sizeof(state->confirmed_route_sha256)) &&
	       terminated_string(state->active_request.cursor,
				 sizeof(state->active_request.cursor)) &&
	       state->active_signature_len <= sizeof(state->active_signature) &&
	       ((state->pending_event_sequence == 0U) ==
		(state->pending_event_occurred_at[0] == '\0')) &&
	       (state->pending_event_sequence == 0U ||
		state->pending_event_sequence == state->next_event_sequence) &&
	       state->crc32 == legacy_state_crc32_v5(state);
}
static void copy_text(char *destination, size_t destination_size, const char *source,
		      size_t source_size)
{
	size_t length = strnlen(source, source_size);

	if (length >= destination_size) {
		length = destination_size - 1U;
	}
	memcpy(destination, source, length);
	destination[length] = '\0';
}

#define MIGRATE_TEXT(destination, source)                                                          \
	copy_text((destination), sizeof(destination), (source), sizeof(source))

static bool legacy_cursor_was_truncated(const char *cursor, size_t capacity)
{
	return strnlen(cursor, capacity) == OTAFLEET_OTA_LEGACY_CURSOR_MAX - 1U;
}

static void discard_unbound_legacy_candidate(struct otafleet_ota_durable_state *destination,
					     uint32_t legacy_phase)
{
	/* A pre-v6 state has no signed source-version snapshot. Preserve the
	 * replay ledger and confirmed inventory, but never resume or report an
	 * unbound candidate as a valid rollback/commit transition. */
	memset(&destination->active_request, 0, sizeof(destination->active_request));
	memset(destination->active_signature, 0, sizeof(destination->active_signature));
	destination->active_signature_len = 0U;
	if (legacy_phase != OTAFLEET_OTA_PHASE_IDLE) {
		destination->phase = OTAFLEET_OTA_PHASE_IDLE;
		destination->downloaded_size = 0U;
		destination->pending_event_sequence = 0U;
		destination->pending_event_occurred_at[0] = '\0';
	}
}
static int migrate_state_v3(struct otafleet_ota_durable_state *destination,
			    const struct otafleet_ota_durable_state_v3 *source)
{
	if (!legacy_state_is_valid_v3(source)) {
		return -EBADMSG;
	}
	otafleet_ota_state_reset(destination);
	destination->phase = source->phase;
	destination->downloaded_size = source->downloaded_size;
	destination->next_event_sequence = source->next_event_sequence;
	if (legacy_cursor_was_truncated(source->cursor, sizeof(source->cursor))) {
		/* Empty means replay safely from the durable transaction boundary. */
		destination->cursor[0] = '\0';
	} else {
		MIGRATE_TEXT(destination->cursor, source->cursor);
	}
	MIGRATE_TEXT(destination->last_transaction_id, source->last_transaction_id);
	MIGRATE_TEXT(destination->last_idempotency_key, source->last_idempotency_key);
	MIGRATE_TEXT(destination->transaction_started_at, source->transaction_started_at);
	MIGRATE_TEXT(destination->event_head_sha256, source->event_head_sha256);
	MIGRATE_TEXT(destination->installed_version, source->installed_version);
	destination->confirmed_route_valid = source->confirmed_route_valid;
	destination->confirmed_route = source->confirmed_route;
	MIGRATE_TEXT(destination->confirmed_route_sha256, source->confirmed_route_sha256);
	discard_unbound_legacy_candidate(destination, source->phase);
	return otafleet_ota_durable_save(destination);
}

static int migrate_state_v4(struct otafleet_ota_durable_state *destination,
			    const struct otafleet_ota_durable_state_v4 *source)
{
	if (!legacy_state_is_valid_v4(source)) {
		return -EBADMSG;
	}
	otafleet_ota_state_reset(destination);
	destination->phase = source->phase;
	destination->downloaded_size = source->downloaded_size;
	destination->next_event_sequence = source->next_event_sequence;
	MIGRATE_TEXT(destination->cursor, source->cursor);
	MIGRATE_TEXT(destination->last_transaction_id, source->last_transaction_id);
	MIGRATE_TEXT(destination->last_idempotency_key, source->last_idempotency_key);
	MIGRATE_TEXT(destination->transaction_started_at, source->transaction_started_at);
	MIGRATE_TEXT(destination->event_head_sha256, source->event_head_sha256);
	MIGRATE_TEXT(destination->installed_version, source->installed_version);
	destination->confirmed_route_valid = source->confirmed_route_valid;
	destination->confirmed_route = source->confirmed_route;
	MIGRATE_TEXT(destination->confirmed_route_sha256, source->confirmed_route_sha256);
	/* v4 had no pending-event record. A command in flight safely recreates it
	 * before the next PUT; an already accepted server event will then remain a
	 * conflict and fail closed instead of being guessed as authoritative.
	 */
	discard_unbound_legacy_candidate(destination, source->phase);
	return otafleet_ota_durable_save(destination);
}

static int migrate_state_v5(struct otafleet_ota_durable_state *destination,
			    const struct otafleet_ota_durable_state_v5 *source)
{
	if (!legacy_state_is_valid_v5(source)) {
		return -EBADMSG;
	}
	otafleet_ota_state_reset(destination);
	destination->next_event_sequence = source->next_event_sequence;
	MIGRATE_TEXT(destination->cursor, source->cursor);
	MIGRATE_TEXT(destination->last_transaction_id, source->last_transaction_id);
	MIGRATE_TEXT(destination->last_idempotency_key, source->last_idempotency_key);
	MIGRATE_TEXT(destination->transaction_started_at, source->transaction_started_at);
	MIGRATE_TEXT(destination->event_head_sha256, source->event_head_sha256);
	MIGRATE_TEXT(destination->installed_version, source->installed_version);
	destination->confirmed_route_valid = source->confirmed_route_valid;
	destination->confirmed_route = source->confirmed_route;
	MIGRATE_TEXT(destination->confirmed_route_sha256, source->confirmed_route_sha256);
	/* v5 candidates omit from_version. They cannot prove the exact prior
	 * version required by v6 local rollback authorization, so leave the
	 * transaction terminalized while retaining replay identity above. */
	discard_unbound_legacy_candidate(destination, source->phase);
	return otafleet_ota_durable_save(destination);
}
static int read_string(size_t len, settings_read_cb read_cb, void *cb_arg, char *output,
		       size_t output_size)
{
	ssize_t result;

	if (len == 0U || len >= output_size) {
		return -EINVAL;
	}
	result = read_cb(cb_arg, output, len);
	if (result != (ssize_t)len) {
		return result < 0 ? (int)result : -EIO;
	}
	output[len] = '\0';
	if (len > 0U && output[len - 1U] == '\0') {
		output[len - 1U] = '\0';
	}
	return 0;
}

static int read_uint32_text(size_t len, settings_read_cb read_cb, void *cb_arg, uint32_t *output)
{
	char value[16];
	char *end = NULL;
	unsigned long parsed;
	int result;

	result = read_string(len, read_cb, cb_arg, value, sizeof(value));
	if (result != 0) {
		return result;
	}
	errno = 0;
	parsed = strtoul(value, &end, 10);
	if (errno != 0 || end == value || *end != '\0' || parsed > UINT32_MAX) {
		return -EINVAL;
	}
	*output = (uint32_t)parsed;
	return 0;
}

static int read_uint64_text(size_t len, settings_read_cb read_cb, void *cb_arg, uint64_t *output)
{
	char value[24];
	char *end = NULL;
	unsigned long long parsed;
	int result;

	result = read_string(len, read_cb, cb_arg, value, sizeof(value));
	if (result != 0) {
		return result;
	}
	errno = 0;
	parsed = strtoull(value, &end, 10);
	if (errno != 0 || end == value || *end != '\0') {
		return -EINVAL;
	}
	*output = (uint64_t)parsed;
	return 0;
}

static int provisioning_setting_set(const char *name, size_t len, settings_read_cb read_cb,
				    void *cb_arg)
{
	uint32_t value;
	int result;

	if (strcmp(name, "control_host") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.control_host,
				   sizeof(loaded.control_host));
	}
	if (strcmp(name, "control_relay_host") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.control_relay_host,
				   sizeof(loaded.control_relay_host));
	}
	if (strcmp(name, "control_port") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.control_port,
				   sizeof(loaded.control_port));
	}
	if (strcmp(name, "artifact_host") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.artifact_host,
				   sizeof(loaded.artifact_host));
	}
	if (strcmp(name, "time_host") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.time_host,
				   sizeof(loaded.time_host));
	}
	if (strcmp(name, "network_link") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.network_link,
				   sizeof(loaded.network_link));
	}
	if (strcmp(name, "network_mode") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.network_mode,
				   sizeof(loaded.network_mode));
	}
	if (strcmp(name, "wifi_ssid") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.wifi_ssid,
				   sizeof(loaded.wifi_ssid));
	}
	if (strcmp(name, "dns_override") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.dns_override,
				   sizeof(loaded.dns_override));
	}
	if (strcmp(name, "dns_fallback") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.dns_fallback,
				   sizeof(loaded.dns_fallback));
	}
	if (strcmp(name, "static_ipv4") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.static_ipv4,
				   sizeof(loaded.static_ipv4));
	}
	if (strcmp(name, "static_netmask") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.static_netmask,
				   sizeof(loaded.static_netmask));
	}
	if (strcmp(name, "static_gateway") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.static_gateway,
				   sizeof(loaded.static_gateway));
	}
	if (strcmp(name, "static_dns") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.static_dns,
				   sizeof(loaded.static_dns));
	}
	if (strcmp(name, "executor_id") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.executor_id,
				   sizeof(loaded.executor_id));
	}
	if (strcmp(name, "tenant_id") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.tenant_id,
				   sizeof(loaded.tenant_id));
	}
	if (strcmp(name, "command_key_name") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.command_key_name,
				   sizeof(loaded.command_key_name));
	}
	if (strcmp(name, "command_key_version") == 0) {
		return read_uint64_text(len, read_cb, cb_arg, &loaded.command_key_version);
	}
	if (strcmp(name, "recovery_allowed_cidr") == 0) {
		return read_string(len, read_cb, cb_arg, loaded.recovery_allowed_cidr,
				   sizeof(loaded.recovery_allowed_cidr));
	}
	result = read_uint32_text(len, read_cb, cb_arg, &value);
	if (result != 0) {
		return result;
	}
	if (strcmp(name, "tls_key_psa_id") == 0) {
		/* Older factory bundles persisted the opaque PSA key identifier even
		 * though production TLS resolves the key exclusively through the
		 * identity credential tag. Accept and validate that redundant record so
		 * an already-enrolled board loads cleanly; never make runtime behavior
		 * depend on it.
		 */
		return value >= PSA_KEY_ID_USER_MIN && value <= PSA_KEY_ID_USER_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "tls_ca_tag") == 0) {
		loaded.tls_ca_tag = (int32_t)value;
		return value <= INT32_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "tls_identity_tag") == 0) {
		loaded.tls_identity_tag = (int32_t)value;
		return value <= INT32_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "relay_ca_tag") == 0) {
		loaded.relay_ca_tag = (int32_t)value;
		return value <= INT32_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "artifact_ca_tag") == 0) {
		loaded.artifact_ca_tag = (int32_t)value;
		return value <= INT32_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "command_key_psa_id") == 0) {
		loaded.command_key_psa_id = value;
		return 0;
	}
	if (strcmp(name, "recovery_enabled") == 0) {
		loaded.recovery_enabled = value == 1U;
		return value <= 1U ? 0 : -ERANGE;
	}
	if (strcmp(name, "recovery_port") == 0) {
		loaded.recovery_port = (uint16_t)value;
		return value > 0U && value <= UINT16_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "recovery_ca_tag") == 0) {
		loaded.recovery_ca_tag = (int32_t)value;
		return value > 0U && value <= INT32_MAX ? 0 : -ERANGE;
	}
	if (strcmp(name, "recovery_identity_tag") == 0) {
		loaded.recovery_identity_tag = (int32_t)value;
		return value > 0U && value <= INT32_MAX ? 0 : -ERANGE;
	}
	return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(otafleet_ota_provisioning, "otafleet/provision", NULL,
			       provisioning_setting_set, NULL, NULL);

static bool identifier_is_safe(const char *value, size_t capacity)
{
	size_t index = 0U;

	for (; index < capacity && value[index] != '\0'; ++index) {
		const char character = value[index];

		if (!((character >= 'a' && character <= 'z') ||
		      (character >= 'A' && character <= 'Z') ||
		      (character >= '0' && character <= '9') || character == '-' ||
		      character == '_' || character == '.' || character == ':')) {
			return false;
		}
	}
	return index > 0U && index < capacity;
}

static bool kms_key_name_is_safe(const char *value, size_t capacity)
{
	static const char prefix[] = "kms://";
	size_t index = sizeof(prefix) - 1U;
	bool host_has_character = false;
	bool path_has_character = false;
	bool has_path = false;

	if (value == NULL || capacity <= index || strncmp(value, prefix, index) != 0) {
		return false;
	}
	for (; index < capacity && value[index] != '\0'; ++index) {
		const char character = value[index];
		const bool alpha_numeric = (character >= 'a' && character <= 'z') ||
					   (character >= 'A' && character <= 'Z') ||
					   (character >= '0' && character <= '9');

		if (!has_path) {
			if (character == '/') {
				if (!host_has_character) {
					return false;
				}
				has_path = true;
				continue;
			}
			if (!alpha_numeric && character != '.' && character != '-') {
				return false;
			}
			host_has_character = true;
			continue;
		}
		if (character == '/') {
			if (!path_has_character) {
				return false;
			}
			path_has_character = false;
			continue;
		}
		if (!alpha_numeric && character != '.' && character != '_' && character != '~' &&
		    character != ':' && character != '-') {
			return false;
		}
		path_has_character = true;
	}
	return index < capacity && has_path && path_has_character;
}

static bool command_key_name_is_safe(const char *value, size_t capacity)
{
	return identifier_is_safe(value, capacity) || kms_key_name_is_safe(value, capacity);
}

static bool uuid_is_valid(const char *value, size_t capacity)
{
	size_t index;

	if (strnlen(value, capacity) != 36U) {
		return false;
	}
	for (index = 0U; index < 36U; ++index) {
		if (index == 8U || index == 13U || index == 18U || index == 23U) {
			if (value[index] != '-') {
				return false;
			}
		} else if (!((value[index] >= '0' && value[index] <= '9') ||
			     (value[index] >= 'a' && value[index] <= 'f'))) {
			return false;
		}
	}
	return value[14] >= '1' && value[14] <= '5' &&
	       (value[19] == '8' || value[19] == '9' || value[19] == 'a' || value[19] == 'b');
}

static bool hostname_is_dns_name(const char *host)
{
	bool has_alpha = false;
	size_t index = 0U;

	for (; index < OTAFLEET_CONTROL_HOST_MAX && host[index] != '\0'; ++index) {
		const char character = host[index];

		if ((character >= 'a' && character <= 'z') ||
		    (character >= 'A' && character <= 'Z')) {
			has_alpha = true;
			continue;
		}
		if ((character >= '0' && character <= '9') || character == '-' ||
		    character == '.') {
			continue;
		}
		return false;
	}
	return index > 0U && index < OTAFLEET_CONTROL_HOST_MAX && has_alpha && host[0] != '.' &&
	       host[index - 1U] != '.';
}

static bool port_is_valid(const char *port)
{
	char *end = NULL;
	unsigned long value;

	errno = 0;
	value = strtoul(port, &end, 10);
	return errno == 0 && end != port && *end == '\0' && value > 0U && value <= 65535U;
}

static bool ipv4_cidr_is_valid(const char *cidr)
{
	char address_text[OTAFLEET_IPV4_TEXT_MAX];
	struct in_addr address;
	const char *slash;
	char *end = NULL;
	unsigned long prefix;
	size_t address_length;
	uint32_t host_address;
	uint32_t mask;

	if (cidr == NULL || (slash = strchr(cidr, '/')) == NULL || strchr(slash + 1, '/') != NULL) {
		return false;
	}
	address_length = (size_t)(slash - cidr);
	if (address_length == 0U || address_length >= sizeof(address_text)) {
		return false;
	}
	memcpy(address_text, cidr, address_length);
	address_text[address_length] = '\0';
	errno = 0;
	prefix = strtoul(slash + 1, &end, 10);
	if (errno != 0 || end == slash + 1 || *end != '\0' || prefix < 8U || prefix > 32U ||
	    net_addr_pton(AF_INET, address_text, &address) != 0) {
		return false;
	}
	host_address = ntohl(address.s_addr);
	mask = prefix == 32U ? UINT32_MAX : UINT32_MAX << (32U - prefix);
	/* Require a canonical unicast management network, never 0/8 or loopback. */
	return (host_address & ~mask) == 0U && (host_address & UINT32_C(0xff000000)) != 0U &&
	       (host_address & UINT32_C(0xff000000)) != UINT32_C(0x7f000000) &&
	       (host_address & UINT32_C(0xf0000000)) != UINT32_C(0xe0000000);
}

static bool provisioning_strings_terminated(const struct otafleet_ota_provisioning *provisioning)
{
	return terminated_string(provisioning->control_host, sizeof(provisioning->control_host)) &&
	       terminated_string(provisioning->control_port, sizeof(provisioning->control_port)) &&
	       terminated_string(provisioning->control_relay_host,
				 sizeof(provisioning->control_relay_host)) &&
	       terminated_string(provisioning->artifact_host,
				 sizeof(provisioning->artifact_host)) &&
	       terminated_string(provisioning->time_host, sizeof(provisioning->time_host)) &&
	       terminated_string(provisioning->network_link, sizeof(provisioning->network_link)) &&
	       terminated_string(provisioning->network_mode, sizeof(provisioning->network_mode)) &&
	       terminated_string(provisioning->wifi_ssid, sizeof(provisioning->wifi_ssid)) &&
	       terminated_string(provisioning->dns_override, sizeof(provisioning->dns_override)) &&
	       terminated_string(provisioning->dns_fallback, sizeof(provisioning->dns_fallback)) &&
	       terminated_string(provisioning->static_ipv4, sizeof(provisioning->static_ipv4)) &&
	       terminated_string(provisioning->static_netmask,
				 sizeof(provisioning->static_netmask)) &&
	       terminated_string(provisioning->static_gateway,
				 sizeof(provisioning->static_gateway)) &&
	       terminated_string(provisioning->static_dns, sizeof(provisioning->static_dns)) &&
	       terminated_string(provisioning->tenant_id, sizeof(provisioning->tenant_id)) &&
	       terminated_string(provisioning->executor_id, sizeof(provisioning->executor_id)) &&
	       terminated_string(provisioning->recovery_allowed_cidr,
				 sizeof(provisioning->recovery_allowed_cidr)) &&
	       terminated_string(provisioning->command_key_name,
				 sizeof(provisioning->command_key_name));
}

bool otafleet_ota_provisioning_is_valid(const struct otafleet_ota_provisioning *provisioning)
{
	struct in_addr address;
	struct in_addr dns_primary_address;
	struct in_addr dns_fallback_address;

	if (provisioning == NULL || !provisioning_strings_terminated(provisioning)) {
		return false;
	}

	const bool dhcp = strcmp(provisioning->network_mode, "dhcp") == 0;
	const bool dns_override =
		(provisioning->dns_override[0] == '\0' ||
		 net_addr_pton(AF_INET, provisioning->dns_override, &dns_primary_address) == 0);
	const bool dns_fallback =
		(provisioning->dns_fallback[0] == '\0' ||
		 (provisioning->dns_override[0] != '\0' &&
		  net_addr_pton(AF_INET, provisioning->dns_fallback, &dns_fallback_address) == 0 &&
		  strcmp(provisioning->dns_override, provisioning->dns_fallback) != 0));
	const bool static_network =
		strcmp(provisioning->network_mode, "static") == 0 &&
		net_addr_pton(AF_INET, provisioning->static_ipv4, &address) == 0 &&
		net_addr_pton(AF_INET, provisioning->static_netmask, &address) == 0 &&
		net_addr_pton(AF_INET, provisioning->static_gateway, &address) == 0 &&
		net_addr_pton(AF_INET, provisioning->static_dns, &address) == 0;
	const bool ethernet = strcmp(provisioning->network_link, "ethernet") == 0 &&
			      provisioning->wifi_ssid[0] == '\0' &&
			      provisioning->wifi_psk_length == 0U;
	const bool wifi = strcmp(provisioning->network_link, "wifi") == 0 && dhcp &&
			  strnlen(provisioning->wifi_ssid, OTAFLEET_WIFI_SSID_MAX + 1U) > 0U &&
			  strnlen(provisioning->wifi_ssid, OTAFLEET_WIFI_SSID_MAX + 1U) <=
				  OTAFLEET_WIFI_SSID_MAX &&
			  provisioning->wifi_psk_length >= 8U &&
			  provisioning->wifi_psk_length <= OTAFLEET_WIFI_PSK_MAX;
	const bool recovery =
		(!provisioning->recovery_enabled ||
		 (provisioning->recovery_port > 0U &&
		  ipv4_cidr_is_valid(provisioning->recovery_allowed_cidr) &&
		  provisioning->recovery_ca_tag > 0 && provisioning->recovery_identity_tag > 0 &&
		  provisioning->recovery_ca_tag != provisioning->recovery_identity_tag &&
		  provisioning->recovery_ca_tag != provisioning->tls_ca_tag &&
		  provisioning->recovery_ca_tag != provisioning->tls_identity_tag &&
		  provisioning->recovery_ca_tag != provisioning->relay_ca_tag &&
		  provisioning->recovery_ca_tag != provisioning->artifact_ca_tag &&
		  provisioning->recovery_identity_tag != provisioning->tls_ca_tag &&
		  provisioning->recovery_identity_tag != provisioning->tls_identity_tag &&
		  provisioning->recovery_identity_tag != provisioning->relay_ca_tag &&
		  provisioning->recovery_identity_tag != provisioning->artifact_ca_tag));

	return hostname_is_dns_name(provisioning->control_host) &&
	       (provisioning->control_relay_host[0] == '\0' ||
		(IS_ENABLED(CONFIG_OTAFLEET_OTA_PUBLIC_RELAY) &&
		 hostname_is_dns_name(provisioning->control_relay_host))) &&
	       hostname_is_dns_name(provisioning->artifact_host) &&
	       hostname_is_dns_name(provisioning->time_host) &&
	       port_is_valid(provisioning->control_port) && dns_override && dns_fallback &&
	       ((ethernet && (dhcp || static_network)) || wifi) && recovery &&
	       uuid_is_valid(provisioning->tenant_id, sizeof(provisioning->tenant_id)) &&
	       uuid_is_valid(provisioning->executor_id, sizeof(provisioning->executor_id)) &&
	       command_key_name_is_safe(provisioning->command_key_name,
					sizeof(provisioning->command_key_name)) &&
	       provisioning->command_key_version > 0U && provisioning->tls_ca_tag > 0 &&
	       provisioning->tls_identity_tag > 0 && provisioning->relay_ca_tag > 0 &&
	       provisioning->artifact_ca_tag > 0 &&
	       provisioning->tls_ca_tag != provisioning->relay_ca_tag &&
	       provisioning->tls_ca_tag != provisioning->artifact_ca_tag &&
	       provisioning->tls_identity_tag != provisioning->relay_ca_tag &&
	       provisioning->tls_identity_tag != provisioning->artifact_ca_tag &&
	       provisioning->relay_ca_tag != provisioning->artifact_ca_tag &&
	       provisioning->command_key_psa_id >= PSA_KEY_ID_USER_MIN &&
	       provisioning->command_key_psa_id <= PSA_KEY_ID_USER_MAX;
}

static int load_wifi_credential(struct otafleet_ota_provisioning *provisioning)
{
	struct otafleet_wifi_credential_record record = {0};
	struct psa_storage_info_t info = {0};
	size_t length = 0U;
	psa_status_t status;

	if (strcmp(provisioning->network_link, "wifi") != 0) {
		return 0;
	}
	status = psa_its_get_info((psa_storage_uid_t)OTAFLEET_WIFI_CREDENTIAL_UID, &info);
	if (status != PSA_SUCCESS || info.size != sizeof(record)) {
		return -ENODATA;
	}
	status = psa_its_get((psa_storage_uid_t)OTAFLEET_WIFI_CREDENTIAL_UID, 0U, sizeof(record),
			     &record, &length);
	if (status != PSA_SUCCESS || length != sizeof(record) ||
	    record.magic != OTAFLEET_WIFI_CREDENTIAL_MAGIC ||
	    record.schema != OTAFLEET_WIFI_CREDENTIAL_SCHEMA || record.reserved != 0U ||
	    record.psk_length < 8U || record.psk_length > OTAFLEET_WIFI_PSK_MAX) {
		memset(&record, 0, sizeof(record));
		return -ENODATA;
	}
	memcpy(provisioning->wifi_psk, record.psk, record.psk_length);
	provisioning->wifi_psk_length = record.psk_length;
	memset(&record, 0, sizeof(record));
	return 0;
}

int otafleet_ota_provisioning_load(struct otafleet_ota_provisioning *provisioning)
{
	int result;

	if (provisioning == NULL) {
		return -EINVAL;
	}
	memset(&loaded, 0, sizeof(loaded));
	result = settings_load_subtree("otafleet/provision");
	if (result != 0) {
		return result;
	}
	/* Preserve deployed Ethernet enrollments created before network_link was
	 * added. New factory bundles always write it explicitly.
	 */
	if (loaded.network_link[0] == '\0') {
		memcpy(loaded.network_link, OTAFLEET_NETWORK_LINK_ETHERNET,
		       sizeof(OTAFLEET_NETWORK_LINK_ETHERNET));
	}
	result = load_wifi_credential(&loaded);
	if (result != 0) {
		LOG_ERR("Wi-Fi credential store load failed: %d", result);
		memset(&loaded, 0, sizeof(loaded));
		return result;
	}
	if (!otafleet_ota_provisioning_is_valid(&loaded)) {
		LOG_ERR("Provisioning record invalid: Wi-Fi SSID=%d PSK=%d relay CA=%d "
			"artifact CA=%d command key=%d",
			loaded.wifi_ssid[0] != '\0', loaded.wifi_psk_length >= 8U,
			loaded.relay_ca_tag > 0, loaded.artifact_ca_tag > 0,
			loaded.command_key_version > 0U);
		memset(loaded.wifi_psk, 0, sizeof(loaded.wifi_psk));
		return -ENODATA;
	}
	*provisioning = loaded;
	return 0;
}

static bool credential_exists(sec_tag_t tag, enum tls_credential_type type)
{
	size_t required = 0U;
	int result = tls_credential_get(tag, type, NULL, &required);

	return (result == -EFBIG && required > 0U) || result == 0;
}

int otafleet_ota_credentials_validate(const struct otafleet_ota_provisioning *provisioning)
{
	psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
	psa_status_t status;
	bool has_private_key;

	if (!otafleet_ota_provisioning_is_valid(provisioning)) {
		return -EINVAL;
	}
	if (!credential_exists(provisioning->tls_ca_tag, TLS_CREDENTIAL_CA_CERTIFICATE) ||
	    !credential_exists(provisioning->relay_ca_tag, TLS_CREDENTIAL_CA_CERTIFICATE) ||
	    !credential_exists(provisioning->artifact_ca_tag, TLS_CREDENTIAL_CA_CERTIFICATE) ||
	    !credential_exists(provisioning->tls_identity_tag, TLS_CREDENTIAL_PUBLIC_CERTIFICATE)) {
		return -EACCES;
	}
	has_private_key =
		credential_exists(provisioning->tls_identity_tag, TLS_CREDENTIAL_PRIVATE_KEY_PSA);
	if (!has_private_key) {
		return -EACCES;
	}
	if (provisioning->recovery_enabled) {
		if (!credential_exists(provisioning->recovery_ca_tag,
				       TLS_CREDENTIAL_CA_CERTIFICATE) ||
		    !credential_exists(provisioning->recovery_identity_tag,
				       TLS_CREDENTIAL_PUBLIC_CERTIFICATE)) {
			return -EACCES;
		}
		has_private_key = credential_exists(provisioning->recovery_identity_tag,
						    TLS_CREDENTIAL_PRIVATE_KEY_PSA) ||
				  credential_exists(provisioning->recovery_identity_tag,
						    TLS_CREDENTIAL_PRIVATE_KEY);
		if (!has_private_key) {
			return -EACCES;
		}
	}
	status =
		psa_get_key_attributes((psa_key_id_t)provisioning->command_key_psa_id, &attributes);
	if (status != PSA_SUCCESS) {
		return -EACCES;
	}
	/*
	 * The pinned PSA backend has no Twisted-Edwards driver. Keep the
	 * non-secret 32-byte Ed25519 public key as persistent PSA raw data and use
	 * MCUboot's Fiat-Crypto verifier. This preserves protected provisioning and
	 * avoids accepting a different signing algorithm.
	 */
	if (psa_get_key_type(&attributes) != PSA_KEY_TYPE_RAW_DATA ||
	    psa_get_key_bits(&attributes) != 256U ||
	    psa_get_key_algorithm(&attributes) != PSA_ALG_NONE ||
	    (psa_get_key_usage_flags(&attributes) & PSA_KEY_USAGE_EXPORT) == 0U ||
	    PSA_KEY_LIFETIME_IS_VOLATILE(psa_get_key_lifetime(&attributes))) {
		psa_reset_key_attributes(&attributes);
		return -EACCES;
	}
	psa_reset_key_attributes(&attributes);
	return 0;
}

int otafleet_ota_durable_load(struct otafleet_ota_durable_state *state)
{
	struct otafleet_ota_durable_state_v3 legacy_v3;
	struct otafleet_ota_durable_state_v4 legacy_v4;
	struct otafleet_ota_durable_state_v5 legacy_v5;
	struct psa_storage_info_t info;
	size_t bytes_read = 0U;
	psa_status_t result;

	if (state == NULL) {
		return -EINVAL;
	}
	result = psa_its_get_info(OTA_STATE_UID, &info);
	if (result == PSA_ERROR_DOES_NOT_EXIST) {
		otafleet_ota_state_reset(state);
		return otafleet_ota_durable_save(state);
	}
	if (result != PSA_SUCCESS) {
		return -EIO;
	}
	if (info.size == sizeof(legacy_v3)) {
		result = psa_its_get(OTA_STATE_UID, 0U, sizeof(legacy_v3), &legacy_v3, &bytes_read);
		if (result != PSA_SUCCESS || bytes_read != sizeof(legacy_v3)) {
			memset(&legacy_v3, 0, sizeof(legacy_v3));
			return -EBADMSG;
		}
		result = migrate_state_v3(state, &legacy_v3);
		memset(&legacy_v3, 0, sizeof(legacy_v3));
		return result;
	}
	if (info.size == sizeof(legacy_v4)) {
		result = psa_its_get(OTA_STATE_UID, 0U, sizeof(legacy_v4), &legacy_v4, &bytes_read);
		if (result != PSA_SUCCESS || bytes_read != sizeof(legacy_v4)) {
			memset(&legacy_v4, 0, sizeof(legacy_v4));
			return -EBADMSG;
		}
		result = migrate_state_v4(state, &legacy_v4);
		memset(&legacy_v4, 0, sizeof(legacy_v4));
		return result;
	}
	if (info.size == sizeof(legacy_v5)) {
		result = psa_its_get(OTA_STATE_UID, 0U, sizeof(legacy_v5), &legacy_v5, &bytes_read);
		if (result != PSA_SUCCESS || bytes_read != sizeof(legacy_v5)) {
			memset(&legacy_v5, 0, sizeof(legacy_v5));
			return -EBADMSG;
		}
		result = migrate_state_v5(state, &legacy_v5);
		memset(&legacy_v5, 0, sizeof(legacy_v5));
		return result;
	}
	result = psa_its_get(OTA_STATE_UID, 0U, sizeof(*state), state, &bytes_read);
	if (result != PSA_SUCCESS || bytes_read != sizeof(*state) ||
	    !otafleet_ota_state_is_valid(state)) {
		memset(state, 0, sizeof(*state));
		return -EBADMSG;
	}
	if (state->phase == OTAFLEET_OTA_PHASE_IDLE &&
	    legacy_cursor_was_truncated(state->cursor, sizeof(state->cursor))) {
		state->cursor[0] = '\0';
		return otafleet_ota_durable_save(state);
	}
	return 0;
}

int otafleet_ota_durable_save(struct otafleet_ota_durable_state *state)
{
	psa_status_t result;

	if (state == NULL) {
		return -EINVAL;
	}
	otafleet_ota_state_seal(state);
	result = psa_its_set(OTA_STATE_UID, sizeof(*state), state, PSA_STORAGE_FLAG_NONE);
	return result == PSA_SUCCESS ? 0 : -EIO;
}
