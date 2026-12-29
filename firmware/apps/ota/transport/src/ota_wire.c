/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_wire.h>
#include <ota_ed25519.h>
#include <ota_json_member.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <psa/crypto.h>
#include <zephyr/data/json.h>
#include <zephyr/sys/base64.h>
#include <zephyr/sys/timeutil.h>

#define COMMAND_PAGE_SCHEMA     "dmi.otafleet.ota-executor-command-page.v2"
#define MANIFEST_SCHEMA         "dmi.otafleet.component-transaction.v1"
#define SIGNATURE_CONTEXT       "dmi.otafleet.component-transaction-signature.v1\0"
#define MAX_SIGNED_MESSAGE_SIZE 8192U
#define WIRE_ARTIFACT_MAX       2U
#define WIRE_COMPONENT_MAX      16U
#define ATOMIC_BUNDLE_SCHEMA    "dmi.otafleet.atomic-multicore-bundle.v2"

struct wire_route {
	char route_id[OTAFLEET_OTA_ID_MAX];
	uint64_t route_version;
	char target_node_id[OTAFLEET_OTA_ID_MAX];
	char executor_node_id[OTAFLEET_OTA_ID_MAX];
	char route_kind[32];
	char transport[24];
	char profile_id[OTAFLEET_OTA_TOKEN_MAX];
	uint64_t profile_version;
	char profile_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char resource_domain[OTAFLEET_OTA_TOKEN_MAX];
	char endpoint_ref[OTAFLEET_OTA_ENDPOINT_REF_MAX];
	bool recovery_only;
};

struct wire_artifact {
	char file[OTAFLEET_OTA_FILE_MAX];
	char sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	uint32_t size;
	char url[OTAFLEET_OTA_URL_MAX];
};

struct wire_manifest_artifact {
	char file[OTAFLEET_OTA_FILE_MAX];
	char sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	uint32_t size;
};

struct wire_manifest_component {
	char type[OTAFLEET_OTA_TOKEN_MAX];
	char protocol[OTAFLEET_OTA_TOKEN_MAX];
	char resource_domain[OTAFLEET_OTA_TOKEN_MAX];
	char from_version[OTAFLEET_OTA_VERSION_MAX];
	char to_version[OTAFLEET_OTA_VERSION_MAX];
	char rollback_strategy[32];
	struct wire_manifest_artifact artifact;
};

struct wire_manifest_bundle {
	char schema[56];
	char format[16];
	bool atomic;
	bool verified;
	char physical_target_id[OTAFLEET_OTA_ID_MAX];
	char target[OTAFLEET_OTA_TOKEN_MAX];
	char artifact_version[OTAFLEET_OTA_VERSION_MAX];
	struct wire_manifest_artifact artifact;
	char manifest_file[OTAFLEET_OTA_FILE_MAX];
	char signature_file[OTAFLEET_OTA_FILE_MAX];
	char manifest_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char signing_algorithm[24];
	char signing_key_id[OTAFLEET_OTA_TOKEN_MAX];
	char signing_public_key_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char profile_id[OTAFLEET_OTA_TOKEN_MAX];
	uint64_t profile_version;
	char profile_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
};

struct wire_manifest {
	char schema[48];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char device_id[OTAFLEET_OTA_ID_MAX];
	char created_at[40];
	char expires_at[40];
	char key_id[OTAFLEET_OTA_TOKEN_MAX];
	uint64_t key_version;
	struct wire_route route;
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct wire_manifest_component components[WIRE_COMPONENT_MAX];
	size_t components_len;
	struct wire_manifest_bundle bundle;
};

struct wire_command {
	char schema[48];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char source[16];
	char signature[96];
	struct wire_artifact artifacts[WIRE_ARTIFACT_MAX];
	size_t artifacts_len;
	struct wire_route route;
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char correlation_id[OTAFLEET_OTA_ID_MAX];
	char idempotency_key[OTAFLEET_OTA_ID_MAX];
	char created_at[40];
	char expires_at[40];
};

struct wire_page {
	char schema[56];
	struct json_obj_token commands;
	struct json_obj_token cursor;
};

struct wire_reconciliation {
	char schema[64];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	uint32_t sequence;
	char event_id[OTAFLEET_OTA_ID_MAX];
	char request_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char type[OTAFLEET_OTA_TOKEN_MAX];
	char status[OTAFLEET_OTA_TOKEN_MAX];
	char last_code[OTAFLEET_OTA_TOKEN_MAX];
	char event_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
};

static char signed_manifest_buffer[MAX_SIGNED_MESSAGE_SIZE];

struct otafleet_ota_wire_probe {
	uint32_t magic;
	uint32_t stage;
	int64_t parsed;
	uint32_t checks;
};

volatile struct otafleet_ota_wire_probe otafleet_ota_wire_probe;

static void wire_probe(uint32_t stage, int64_t parsed, uint32_t checks)
{
	otafleet_ota_wire_probe.magic = UINT32_C(0x45574650);
	otafleet_ota_wire_probe.stage = stage;
	otafleet_ota_wire_probe.parsed = parsed;
	otafleet_ota_wire_probe.checks = checks;
}

static const struct json_obj_descr route_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_route, route_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, route_version, JSON_TOK_UINT64),
	JSON_OBJ_DESCR_PRIM(struct wire_route, target_node_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, executor_node_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, route_kind, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, transport, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, profile_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, profile_version, JSON_TOK_UINT64),
	JSON_OBJ_DESCR_PRIM(struct wire_route, profile_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, resource_domain, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, endpoint_ref, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_route, recovery_only, JSON_TOK_TRUE),
};

static const struct json_obj_descr artifact_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_artifact, file, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_artifact, sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_artifact, size, JSON_TOK_UINT),
	JSON_OBJ_DESCR_PRIM(struct wire_artifact, url, JSON_TOK_STRING_BUF),
};

static const struct json_obj_descr manifest_artifact_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_artifact, file, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_artifact, sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_artifact, size, JSON_TOK_UINT),
};

static const struct json_obj_descr manifest_component_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, type, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, protocol, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, resource_domain, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, from_version, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, to_version, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_component, rollback_strategy, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_OBJECT(struct wire_manifest_component, artifact, manifest_artifact_descr),
};

static const struct json_obj_descr manifest_bundle_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, schema, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, format, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, atomic, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, verified, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, physical_target_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, target, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, artifact_version, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_OBJECT(struct wire_manifest_bundle, artifact, manifest_artifact_descr),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, manifest_file, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, signature_file, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, manifest_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, signing_algorithm, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, signing_key_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, signing_public_key_sha256,
			    JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, profile_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, profile_version, JSON_TOK_UINT64),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest_bundle, profile_sha256, JSON_TOK_STRING_BUF),
};

static const struct json_obj_descr manifest_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, schema, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, transaction_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, device_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, created_at, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, expires_at, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, key_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, key_version, JSON_TOK_UINT64),
	JSON_OBJ_DESCR_OBJECT(struct wire_manifest, route, route_descr),
	JSON_OBJ_DESCR_PRIM(struct wire_manifest, route_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct wire_manifest, components, WIRE_COMPONENT_MAX,
				 components_len, manifest_component_descr,
				 ARRAY_SIZE(manifest_component_descr)),
	JSON_OBJ_DESCR_OBJECT(struct wire_manifest, bundle, manifest_bundle_descr),
};

static const struct json_obj_descr command_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_command, schema, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, transaction_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, source, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, signature, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct wire_command, artifacts, WIRE_ARTIFACT_MAX, artifacts_len,
				 artifact_descr, ARRAY_SIZE(artifact_descr)),
	JSON_OBJ_DESCR_OBJECT(struct wire_command, route, route_descr),
	JSON_OBJ_DESCR_PRIM(struct wire_command, route_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, correlation_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, idempotency_key, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, created_at, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_command, expires_at, JSON_TOK_STRING_BUF),
};

static const struct json_obj_descr reconciliation_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, schema, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, transaction_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, sequence, JSON_TOK_UINT),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, event_id, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, request_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, route_sha256, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, type, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, status, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, last_code, JSON_TOK_STRING_BUF),
	JSON_OBJ_DESCR_PRIM(struct wire_reconciliation, event_sha256, JSON_TOK_STRING_BUF),
};

#define COPY_FIELD(destination, source)                                                            \
	(void)snprintf((destination), sizeof(destination), "%s", (source))

static bool all_fields_present(int64_t parsed, size_t field_count)
{
	uint64_t expected;

	if (parsed < 0 || field_count == 0U || field_count >= 63U) {
		return false;
	}
	expected = (UINT64_C(1) << field_count) - 1U;
	return ((uint64_t)parsed & expected) == expected;
}

static bool all_fields_except_last_present(int64_t parsed, size_t field_count)
{
	uint64_t expected;

	if (parsed < 0 || field_count < 2U || field_count >= 63U) {
		return false;
	}
	expected = (UINT64_C(1) << (field_count - 1U)) - 1U;
	return ((uint64_t)parsed & expected) == expected;
}

static bool bundle_field_present(int64_t parsed, size_t field_count)
{
	return parsed >= 0 && field_count > 0U && field_count < 63U &&
	       (((uint64_t)parsed & (UINT64_C(1) << (field_count - 1U))) != 0U);
}

static bool valid_atomic_manifest(const struct wire_manifest *manifest,
				  const struct wire_command *command)
{
	const struct wire_manifest_bundle *bundle = &manifest->bundle;

	if (manifest->components_len < 2U || strcmp(bundle->schema, ATOMIC_BUNDLE_SCHEMA) != 0 ||
	    strcmp(bundle->format, "tar") != 0 || !bundle->atomic || !bundle->verified ||
	    strcmp(bundle->physical_target_id, manifest->device_id) != 0 ||
	    strcmp(bundle->artifact_version, manifest->components[0].to_version) != 0 ||
	    strcmp(bundle->manifest_file, "manifest.json") != 0 ||
	    strcmp(bundle->signature_file, "manifest.sig") != 0 ||
	    strcmp(bundle->signing_algorithm, "ed25519") != 0 ||
	    strcmp(bundle->profile_id, manifest->route.profile_id) != 0 ||
	    bundle->profile_version != manifest->route.profile_version ||
	    strcmp(bundle->profile_sha256, manifest->route.profile_sha256) != 0 ||
	    command->artifacts_len != 1U ||
	    strcmp(command->artifacts[0].file, bundle->artifact.file) != 0 ||
	    strcmp(command->artifacts[0].sha256, bundle->artifact.sha256) != 0 ||
	    command->artifacts[0].size != bundle->artifact.size) {
		return false;
	}
	for (size_t index = 0U; index < manifest->components_len; ++index) {
		const struct wire_manifest_component *component = &manifest->components[index];

		if (strcmp(component->protocol, OTAFLEET_OTA_MANIFEST_PROTOCOL) != 0 ||
		    strcmp(component->rollback_strategy, "dual_bank") != 0 ||
		    strcmp(component->resource_domain, manifest->route.resource_domain) != 0 ||
		    strcmp(component->to_version, bundle->artifact_version) != 0) {
			return false;
		}
	}
	return true;
}

static void copy_route(struct otafleet_ota_route_snapshot *output, const struct wire_route *input)
{
	COPY_FIELD(output->route_id, input->route_id);
	output->route_version = input->route_version;
	COPY_FIELD(output->target_node_id, input->target_node_id);
	COPY_FIELD(output->executor_node_id, input->executor_node_id);
	COPY_FIELD(output->route_kind, input->route_kind);
	COPY_FIELD(output->transport, input->transport);
	COPY_FIELD(output->profile_id, input->profile_id);
	output->profile_version = input->profile_version;
	COPY_FIELD(output->profile_sha256, input->profile_sha256);
	COPY_FIELD(output->resource_domain, input->resource_domain);
	COPY_FIELD(output->endpoint_ref, input->endpoint_ref);
	output->recovery_only = input->recovery_only;
}

static bool leap_year(int year)
{
	return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int decimal(const char *value, size_t length, int *output)
{
	int parsed = 0;

	for (size_t i = 0U; i < length; ++i) {
		if (value[i] < '0' || value[i] > '9') {
			return -EINVAL;
		}
		parsed = parsed * 10 + value[i] - '0';
	}
	*output = parsed;
	return 0;
}

static int parse_rfc3339_utc(const char *value, int64_t *milliseconds)
{
	static const int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	struct tm calendar = {0};
	size_t length = strlen(value);
	size_t cursor = 19U;
	int year;
	int month;
	int day;
	int hour;
	int minute;
	int second;
	int fraction_ms = 0;
	int fraction_digits = 0;
	int64_t seconds;

	if (length < 20U || value[4] != '-' || value[7] != '-' || value[10] != 'T' ||
	    value[13] != ':' || value[16] != ':' || decimal(value, 4U, &year) != 0 ||
	    decimal(value + 5, 2U, &month) != 0 || decimal(value + 8, 2U, &day) != 0 ||
	    decimal(value + 11, 2U, &hour) != 0 || decimal(value + 14, 2U, &minute) != 0 ||
	    decimal(value + 17, 2U, &second) != 0) {
		return -EINVAL;
	}
	if (value[cursor] == '.') {
		++cursor;
		while (cursor < length && value[cursor] >= '0' && value[cursor] <= '9') {
			if (fraction_digits < 3) {
				fraction_ms = fraction_ms * 10 + value[cursor] - '0';
			}
			++fraction_digits;
			++cursor;
		}
		if (fraction_digits == 0 || fraction_digits > 9) {
			return -EINVAL;
		}
		while (fraction_digits < 3) {
			fraction_ms *= 10;
			++fraction_digits;
		}
	}
	if (cursor + 1U != length || value[cursor] != 'Z' || year < 2025 || month < 1 ||
	    month > 12 || day < 1 ||
	    day > days_in_month[month - 1] + (month == 2 && leap_year(year) ? 1 : 0) || hour > 23 ||
	    minute > 59 || second > 59) {
		return -EINVAL;
	}
	calendar.tm_year = year - 1900;
	calendar.tm_mon = month - 1;
	calendar.tm_mday = day;
	calendar.tm_hour = hour;
	calendar.tm_min = minute;
	calendar.tm_sec = second;
	seconds = timeutil_timegm64(&calendar);
	if (seconds < 0 || seconds > (INT64_MAX - fraction_ms) / 1000) {
		return -ERANGE;
	}
	*milliseconds = seconds * 1000 + fraction_ms;
	return 0;
}

static bool route_equal(const struct otafleet_ota_route_snapshot *left,
			const struct wire_route *right)
{
	struct otafleet_ota_route_snapshot copied = {0};
	char left_json[1024];
	char right_json[1024];

	copy_route(&copied, right);
	return otafleet_ota_canonical_route(left, left_json, sizeof(left_json)) > 0 &&
	       otafleet_ota_canonical_route(&copied, right_json, sizeof(right_json)) > 0 &&
	       strcmp(left_json, right_json) == 0;
}

static bool sha256_hex(const uint8_t *data, size_t data_length,
		       char hex[OTAFLEET_OTA_SHA256_HEX_LEN + 1U])
{
	uint8_t digest[32];
	size_t digest_length = 0U;

	if (psa_hash_compute(PSA_ALG_SHA_256, data, data_length, digest, sizeof(digest),
			     &digest_length) != PSA_SUCCESS ||
	    digest_length != sizeof(digest)) {
		return false;
	}
	for (size_t i = 0U; i < sizeof(digest); ++i) {
		(void)snprintf(hex + i * 2U, 3U, "%02x", digest[i]);
	}
	hex[OTAFLEET_OTA_SHA256_HEX_LEN] = '\0';
	return true;
}

static bool route_digest_valid(const struct otafleet_ota_request *request)
{
	char canonical[1024];
	char hex[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	int canonical_length;

	canonical_length =
		otafleet_ota_canonical_route(&request->route, canonical, sizeof(canonical));
	if (canonical_length <= 0 ||
	    !sha256_hex((const uint8_t *)canonical, (size_t)canonical_length, hex)) {
		return false;
	}
	return strcmp(hex, request->route_sha256) == 0;
}

static int decode_signature(const char *encoded, uint8_t signature[64], size_t *signature_length)
{
	size_t length = strlen(encoded);
	int result;

	if (length != 88U || encoded[86] != '=' || encoded[87] != '=') {
		return -EBADMSG;
	}
	result = base64_decode(signature, 64U, signature_length, (const uint8_t *)encoded, length);
	return result == 0 && *signature_length == 64U ? 0 : -EBADMSG;
}

static bool whitespace(char character)
{
	return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

static void skip_whitespace(char **cursor, char *limit)
{
	while (*cursor < limit && whitespace(**cursor)) {
		++*cursor;
	}
}

static int unescaped_string(char **cursor, char *limit, struct json_obj_token *value)
{
	char *start;

	if (*cursor >= limit || **cursor != '"') {
		return -EBADMSG;
	}
	start = ++*cursor;
	while (*cursor < limit && **cursor != '"') {
		if (**cursor == '\\' || (unsigned char)**cursor < 0x20U) {
			return -EBADMSG;
		}
		++*cursor;
	}
	if (*cursor >= limit) {
		return -EBADMSG;
	}
	value->start = start;
	value->length = (size_t)(*cursor - start);
	++*cursor;
	return 0;
}

static int json_array_token(char **cursor, char *limit, struct json_obj_token *value)
{
	char *start = *cursor;
	unsigned int depth = 0U;
	bool in_string = false;
	bool escaped = false;

	if (start >= limit || *start != '[') {
		return -EBADMSG;
	}
	for (; *cursor < limit; ++*cursor) {
		char character = **cursor;

		if (in_string) {
			if (escaped) {
				escaped = false;
			} else if (character == '\\') {
				escaped = true;
			} else if (character == '"') {
				in_string = false;
			}
			continue;
		}
		if (character == '"') {
			in_string = true;
		} else if (character == '[') {
			++depth;
		} else if (character == ']' && --depth == 0U) {
			++*cursor;
			value->start = start;
			value->length = (size_t)(*cursor - start);
			return 0;
		}
	}
	return -EBADMSG;
}

static int parse_page_envelope(char *json, size_t json_length, struct wire_page *page)
{
	char *cursor = json;
	char *limit = json + json_length;
	uint32_t fields = 0U;

	skip_whitespace(&cursor, limit);
	if (cursor >= limit || *cursor++ != '{') {
		return -EBADMSG;
	}
	for (;;) {
		struct json_obj_token key = {0};
		struct json_obj_token value = {0};
		uint32_t field;
		int result;

		skip_whitespace(&cursor, limit);
		if (cursor < limit && *cursor == '}') {
			++cursor;
			break;
		}
		result = unescaped_string(&cursor, limit, &key);
		if (result != 0) {
			return result;
		}
		skip_whitespace(&cursor, limit);
		if (cursor >= limit || *cursor++ != ':') {
			return -EBADMSG;
		}
		skip_whitespace(&cursor, limit);

		if (key.length == 6U && memcmp(key.start, "schema", 6U) == 0) {
			field = 1U;
			result = unescaped_string(&cursor, limit, &value);
			if (result == 0 && value.length < sizeof(page->schema)) {
				memcpy(page->schema, value.start, value.length);
				page->schema[value.length] = '\0';
			} else {
				return result != 0 ? result : -E2BIG;
			}
		} else if (key.length == 8U && memcmp(key.start, "commands", 8U) == 0) {
			field = 2U;
			result = json_array_token(&cursor, limit, &page->commands);
			if (result != 0) {
				return result;
			}
		} else if (key.length == 6U && memcmp(key.start, "cursor", 6U) == 0) {
			field = 4U;
			result = unescaped_string(&cursor, limit, &page->cursor);
			if (result != 0) {
				return result;
			}
		} else {
			return -EBADMSG;
		}
		if ((fields & field) != 0U) {
			return -EBADMSG;
		}
		fields |= field;

		skip_whitespace(&cursor, limit);
		if (cursor < limit && *cursor == ',') {
			++cursor;
			continue;
		}
		if (cursor < limit && *cursor == '}') {
			++cursor;
			break;
		}
		return -EBADMSG;
	}
	skip_whitespace(&cursor, limit);
	return fields == 7U && cursor == limit ? (int)fields : -EBADMSG;
}

static int object_end(char *start, char *limit, char **end)
{
	unsigned int depth = 0U;
	bool in_string = false;
	bool escaped = false;

	if (start >= limit || *start != '{') {
		return -EBADMSG;
	}
	for (char *cursor = start; cursor < limit; ++cursor) {
		if (in_string) {
			if (escaped) {
				escaped = false;
			} else if (*cursor == '\\') {
				escaped = true;
			} else if (*cursor == '"') {
				in_string = false;
			}
			continue;
		}
		if (*cursor == '"') {
			in_string = true;
		} else if (*cursor == '{') {
			++depth;
		} else if (*cursor == '}' && --depth == 0U) {
			*end = cursor + 1;
			return 0;
		}
	}
	return -EBADMSG;
}

static int command_from_array(const struct json_obj_token *array, char **command,
			      size_t *command_length, bool *has_command)
{
	char *cursor = array->start + 1;
	char *limit = array->start + array->length;
	char *end;

	while (cursor < limit && whitespace(*cursor)) {
		++cursor;
	}
	if (cursor < limit && *cursor == ']') {
		*has_command = false;
		return 0;
	}
	if (object_end(cursor, limit, &end) != 0) {
		return -EBADMSG;
	}
	for (char *tail = end; tail < limit; ++tail) {
		if (!whitespace(*tail) && *tail != ']') {
			return -E2BIG;
		}
	}
	*command = cursor;
	*command_length = (size_t)(end - cursor);
	*has_command = true;
	return 0;
}

static int extract_manifest(const char *json, size_t json_length, const uint8_t **manifest,
			    size_t *manifest_length)
{
	const char *value;
	size_t value_length;
	int result;

	result = otafleet_json_extract_top_level_object_member(json, json_length, "manifest",
							       &value, &value_length);
	if (result != 0) {
		return result == -E2BIG ? result : -EBADMSG;
	}
	if (value_length >= sizeof(signed_manifest_buffer)) {
		return -E2BIG;
	}
	memcpy(signed_manifest_buffer, value, value_length);
	signed_manifest_buffer[value_length] = '\0';
	*manifest = (const uint8_t *)signed_manifest_buffer;
	*manifest_length = value_length;
	return 0;
}

static int parse_command(char *json, size_t json_length, const char *trusted_key_name,
			 uint64_t trusted_key_version, struct otafleet_ota_command_page *page)
{
	struct wire_command wire = {0};
	struct wire_manifest manifest = {0};
	const struct wire_manifest_artifact *signed_artifact;
	const struct wire_artifact *download = NULL;
	bool atomic_bundle;
	int64_t parsed;

	parsed = json_obj_parse(json, json_length, command_descr, ARRAY_SIZE(command_descr), &wire);
	wire_probe(200U, parsed, 0U);
	if (!all_fields_present(parsed, ARRAY_SIZE(command_descr)) || wire.artifacts_len == 0U ||
	    extract_manifest(json, json_length, &page->signed_manifest,
			     &page->signed_manifest_length) != 0) {
		wire_probe(201U, parsed,
			   all_fields_present(parsed, ARRAY_SIZE(command_descr)) |
				   (wire.artifacts_len > 0U ? 2U : 0U));
		return -EBADMSG;
	}
	parsed = json_obj_parse(signed_manifest_buffer, page->signed_manifest_length,
				manifest_descr, ARRAY_SIZE(manifest_descr), &manifest);
	wire_probe(210U, parsed, 0U);
	atomic_bundle = bundle_field_present(parsed, ARRAY_SIZE(manifest_descr));
	if (!all_fields_except_last_present(parsed, ARRAY_SIZE(manifest_descr)) ||
	    manifest.components_len == 0U || strcmp(manifest.schema, MANIFEST_SCHEMA) != 0 ||
	    strcmp(wire.schema, OTAFLEET_OTA_SCHEMA) != 0 ||
	    strcmp(wire.transaction_id, manifest.transaction_id) != 0 ||
	    strcmp(wire.created_at, manifest.created_at) != 0 ||
	    strcmp(wire.expires_at, manifest.expires_at) != 0 ||
	    strcmp(wire.route_sha256, manifest.route_sha256) != 0 ||
	    strcmp(manifest.key_id, trusted_key_name) != 0 ||
	    manifest.key_version != trusted_key_version ||
	    (atomic_bundle ? !valid_atomic_manifest(&manifest, &wire)
			   : (manifest.components_len != 1U ||
			      strcmp(manifest.components[0].protocol,
				     OTAFLEET_OTA_MANIFEST_PROTOCOL) != 0 ||
			      strcmp(manifest.components[0].rollback_strategy, "dual_bank") != 0 ||
			      strcmp(manifest.components[0].resource_domain,
				     wire.route.resource_domain) != 0))) {
		uint32_t checks = 0U;

		checks |= all_fields_except_last_present(parsed, ARRAY_SIZE(manifest_descr)) ? 1U
											     : 0U;
		checks |= manifest.components_len > 0U ? 2U : 0U;
		checks |= strcmp(manifest.schema, MANIFEST_SCHEMA) == 0 ? 4U : 0U;
		checks |= strcmp(wire.schema, OTAFLEET_OTA_SCHEMA) == 0 ? 8U : 0U;
		checks |= strcmp(wire.transaction_id, manifest.transaction_id) == 0 ? 16U : 0U;
		checks |= strcmp(wire.created_at, manifest.created_at) == 0 ? 32U : 0U;
		checks |= strcmp(wire.expires_at, manifest.expires_at) == 0 ? 64U : 0U;
		checks |= strcmp(wire.route_sha256, manifest.route_sha256) == 0 ? 128U : 0U;
		checks |= strcmp(manifest.key_id, trusted_key_name) == 0 ? 256U : 0U;
		checks |= manifest.key_version == trusted_key_version ? 512U : 0U;
		checks |=
			strcmp(manifest.components[0].protocol, OTAFLEET_OTA_MANIFEST_PROTOCOL) == 0
				? 1024U
				: 0U;
		checks |= strcmp(manifest.components[0].rollback_strategy, "dual_bank") == 0 ? 2048U
											     : 0U;
		checks |= strcmp(manifest.components[0].resource_domain,
				 wire.route.resource_domain) == 0
				  ? 4096U
				  : 0U;
		wire_probe(211U, parsed, checks);
		return -EBADMSG;
	}
	memset(&page->request, 0, sizeof(page->request));
	if (!sha256_hex((const uint8_t *)json, json_length, page->request.request_sha256)) {
		return -EIO;
	}
	COPY_FIELD(page->request.schema, wire.schema);
	COPY_FIELD(page->request.transaction_id, wire.transaction_id);
	COPY_FIELD(page->request.source, wire.source);
	COPY_FIELD(page->request.correlation_id, wire.correlation_id);
	COPY_FIELD(page->request.idempotency_key, wire.idempotency_key);
	COPY_FIELD(page->request.route_sha256, wire.route_sha256);
	COPY_FIELD(page->request.from_version, manifest.components[0].from_version);
	COPY_FIELD(page->request.target_version, manifest.components[0].to_version);
	copy_route(&page->request.route, &wire.route);
	if (strcmp(manifest.device_id, page->request.route.executor_node_id) != 0 ||
	    !route_equal(&page->request.route, &manifest.route) ||
	    parse_rfc3339_utc(wire.created_at, &page->request.created_at_ms) != 0 ||
	    parse_rfc3339_utc(wire.expires_at, &page->request.expires_at_ms) != 0) {
		wire_probe(220U, parsed, 0U);
		return -EBADMSG;
	}
	signed_artifact =
		atomic_bundle ? &manifest.bundle.artifact : &manifest.components[0].artifact;
	for (size_t i = 0U; i < wire.artifacts_len; ++i) {
		if (strcmp(wire.artifacts[i].file, signed_artifact->file) == 0 &&
		    strcmp(wire.artifacts[i].sha256, signed_artifact->sha256) == 0 &&
		    wire.artifacts[i].size == signed_artifact->size) {
			if (download != NULL) {
				return -EBADMSG;
			}
			download = &wire.artifacts[i];
		}
	}
	if (download == NULL ||
	    decode_signature(wire.signature, page->signature, &page->signature_length) != 0) {
		wire_probe(230U, parsed, download != NULL ? 1U : 0U);
		return -EBADMSG;
	}
	COPY_FIELD(page->request.artifact.file, download->file);
	COPY_FIELD(page->request.artifact.sha256, download->sha256);
	COPY_FIELD(page->request.artifact.url, download->url);
	page->request.artifact.size = download->size;
	page->route_digest_valid = route_digest_valid(&page->request);
	return 0;
}

int otafleet_ota_parse_command_page(char *json, size_t json_length, const char *trusted_key_name,
				    uint64_t trusted_key_version,
				    struct otafleet_ota_command_page *page)
{
	struct wire_page wire = {0};
	char *command = NULL;
	size_t command_length = 0U;
	int parsed;
	int result;

	if (json == NULL || json_length == 0U || trusted_key_name == NULL ||
	    trusted_key_name[0] == '\0' || trusted_key_version == 0U || page == NULL) {
		return -EINVAL;
	}
	memset(page, 0, sizeof(*page));
	parsed = parse_page_envelope(json, json_length, &wire);
	wire_probe(100U, parsed, 0U);
	if (parsed != 7 || strcmp(wire.schema, COMMAND_PAGE_SCHEMA) != 0 ||
	    wire.cursor.start == NULL || wire.cursor.length >= OTAFLEET_OTA_WIRE_CURSOR_MAX ||
	    command_from_array(&wire.commands, &command, &command_length, &page->has_command) !=
		    0) {
		wire_probe(101U, parsed, parsed == 7 ? 1U : 0U);
		return -EBADMSG;
	}
	memcpy(page->cursor, wire.cursor.start, wire.cursor.length);
	page->cursor[wire.cursor.length] = '\0';
	if (!page->has_command) {
		return 0;
	}
	result =
		parse_command(command, command_length, trusted_key_name, trusted_key_version, page);
	if (result != 0) {
		return result;
	}
	COPY_FIELD(page->request.cursor, page->cursor);
	return 0;
}

int otafleet_ota_parse_event_reconciliation(
	char *json, size_t json_length, struct otafleet_ota_event_reconciliation *reconciliation)
{
	struct wire_reconciliation wire = {0};
	int64_t parsed;

	if (json == NULL || json_length == 0U || reconciliation == NULL) {
		return -EINVAL;
	}
	parsed = json_obj_parse(json, json_length, reconciliation_descr,
				ARRAY_SIZE(reconciliation_descr), &wire);
	if (!all_fields_present(parsed, ARRAY_SIZE(reconciliation_descr)) ||
	    strcmp(wire.schema, "dmi.otafleet.ota-executor-event-reconciliation.v1") != 0 ||
	    wire.sequence == 0U) {
		return -EBADMSG;
	}
	memset(reconciliation, 0, sizeof(*reconciliation));
	reconciliation->sequence = wire.sequence;
	COPY_FIELD(reconciliation->transaction_id, wire.transaction_id);
	COPY_FIELD(reconciliation->event_id, wire.event_id);
	COPY_FIELD(reconciliation->request_sha256, wire.request_sha256);
	COPY_FIELD(reconciliation->route_sha256, wire.route_sha256);
	COPY_FIELD(reconciliation->type, wire.type);
	COPY_FIELD(reconciliation->status, wire.status);
	COPY_FIELD(reconciliation->last_code, wire.last_code);
	COPY_FIELD(reconciliation->event_sha256, wire.event_sha256);
	return 0;
}

bool otafleet_ota_verify_ed25519_signature(const uint8_t *manifest, size_t manifest_length,
					   const uint8_t *signature, size_t signature_length,
					   void *key_id_context)
{
	static uint8_t signed_message[MAX_SIGNED_MESSAGE_SIZE];
	const psa_key_id_t key_id = (psa_key_id_t)(uintptr_t)key_id_context;
	const size_t context_length = sizeof(SIGNATURE_CONTEXT) - 1U;
	uint8_t public_key[32];
	size_t public_key_length = 0U;
	bool valid;

	if (manifest == NULL || signature == NULL || key_id_context == NULL ||
	    signature_length != 64U || manifest_length > sizeof(signed_message) - context_length) {
		return false;
	}
	if (psa_export_key(key_id, public_key, sizeof(public_key), &public_key_length) !=
		    PSA_SUCCESS ||
	    public_key_length != sizeof(public_key)) {
		return false;
	}
	memcpy(signed_message, SIGNATURE_CONTEXT, context_length);
	memcpy(signed_message + context_length, manifest, manifest_length);
	valid = otafleet_ed25519_verify_message(signed_message, context_length + manifest_length,
						signature, public_key);
	memset(public_key, 0, sizeof(public_key));
	memset(signed_message, 0, context_length + manifest_length);
	return valid;
}
