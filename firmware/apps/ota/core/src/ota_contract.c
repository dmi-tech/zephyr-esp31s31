/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_contract.h>

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define CLOCK_MINIMUM_TRUSTED_MS      INT64_C(1735689600000)
#define MAX_CREATED_AT_FUTURE_SKEW_MS INT64_C(300000)
#define MAX_COMMAND_LIFETIME_MS       INT64_C(2592000000)

struct output_buffer {
	char *data;
	size_t size;
	size_t used;
	bool failed;
};

static size_t bounded_length(const char *value, size_t capacity)
{
	size_t length = 0U;

	while (length < capacity && value[length] != '\0') {
		++length;
	}
	return length;
}

static bool bounded_string(const char *value, size_t capacity, bool allow_empty)
{
	size_t length;

	if (value == NULL) {
		return false;
	}
	length = bounded_length(value, capacity);
	if (length == capacity || (!allow_empty && length == 0U)) {
		return false;
	}
	for (size_t i = 0U; i < length; ++i) {
		if ((unsigned char)value[i] < 0x20U) {
			return false;
		}
	}
	return true;
}

static bool lower_hex(const char *value, size_t length)
{
	if (bounded_length(value, length + 1U) != length) {
		return false;
	}
	for (size_t i = 0U; i < length; ++i) {
		if (!((value[i] >= '0' && value[i] <= '9') ||
		      (value[i] >= 'a' && value[i] <= 'f'))) {
			return false;
		}
	}
	return true;
}

static bool uuid(const char *value, size_t capacity);
static bool request_strings_are_bounded(const struct otafleet_ota_request *request);

struct release_version {
	uint64_t core[3];
	const char *prerelease;
	size_t prerelease_length;
};

static bool release_identifier_character(char value)
{
	return (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') ||
	       (value >= 'a' && value <= 'z') || value == '-';
}

static bool release_identifier_list(const char *begin, const char *end)
{
	const char *identifier = begin;

	if (begin == end) {
		return false;
	}
	for (const char *cursor = begin; cursor < end; ++cursor) {
		if (*cursor == '.') {
			if (cursor == identifier) {
				return false;
			}
			identifier = cursor + 1;
		} else if (!release_identifier_character(*cursor)) {
			return false;
		}
	}
	return identifier != end;
}

static bool parse_release_core(const char **cursor, uint64_t *value)
{
	const char *start = *cursor;
	uint64_t parsed = 0U;

	if (*start < '0' || *start > '9') {
		return false;
	}
	while (**cursor >= '0' && **cursor <= '9') {
		uint64_t digit = (uint64_t)(**cursor - '0');

		if (parsed > (UINT64_MAX - digit) / 10U) {
			return false;
		}
		parsed = parsed * 10U + digit;
		++*cursor;
	}
	if (*cursor - start > 1U && start[0] == '0') {
		return false;
	}
	*value = parsed;
	return true;
}

static bool parse_release_version(const char *value, struct release_version *parsed)
{
	const char *cursor = value;

	if (value == NULL || parsed == NULL ||
	    !bounded_string(value, OTAFLEET_OTA_VERSION_MAX, false)) {
		return false;
	}
	memset(parsed, 0, sizeof(*parsed));
	if (*cursor == 'v') {
		++cursor;
	}
	for (size_t index = 0U; index < 3U; ++index) {
		if (!parse_release_core(&cursor, &parsed->core[index])) {
			return false;
		}
		if (*cursor != '.') {
			break;
		}
		if (index == 2U) {
			return false;
		}
		++cursor;
	}
	if (*cursor == '-') {
		const char *start = ++cursor;

		while (*cursor != '\0' && *cursor != '+') {
			++cursor;
		}
		if (!release_identifier_list(start, cursor)) {
			return false;
		}
		parsed->prerelease = start;
		parsed->prerelease_length = (size_t)(cursor - start);
	}
	if (*cursor == '+') {
		const char *start = ++cursor;

		while (*cursor != '\0') {
			++cursor;
		}
		if (!release_identifier_list(start, cursor)) {
			return false;
		}
	}
	return *cursor == '\0';
}

static bool release_numeric_identifier(const char *begin, size_t length)
{
	if (length == 0U) {
		return false;
	}
	for (size_t index = 0U; index < length; ++index) {
		if (begin[index] < '0' || begin[index] > '9') {
			return false;
		}
	}
	return true;
}

static int compare_release_identifier(const char *left, size_t left_length, const char *right,
				      size_t right_length)
{
	bool left_numeric = release_numeric_identifier(left, left_length);
	bool right_numeric = release_numeric_identifier(right, right_length);

	if (left_numeric && right_numeric) {
		if (left_length < right_length) {
			return -1;
		}
		if (left_length > right_length) {
			return 1;
		}
	} else if (left_numeric != right_numeric) {
		return left_numeric ? -1 : 1;
	}
	if (left_length < right_length && memcmp(left, right, left_length) == 0) {
		return -1;
	}
	if (left_length > right_length && memcmp(left, right, right_length) == 0) {
		return 1;
	}
	int comparison =
		memcmp(left, right, left_length < right_length ? left_length : right_length);
	return comparison < 0 ? -1 : comparison > 0 ? 1 : 0;
}

static int compare_prerelease(const struct release_version *left,
			      const struct release_version *right)
{
	const char *left_cursor;
	const char *right_cursor;
	const char *left_end;
	const char *right_end;

	if (left->prerelease == NULL || right->prerelease == NULL) {
		if (left->prerelease == right->prerelease) {
			return 0;
		}
		return left->prerelease == NULL ? 1 : -1;
	}
	left_cursor = left->prerelease;
	right_cursor = right->prerelease;
	left_end = left->prerelease + left->prerelease_length;
	right_end = right->prerelease + right->prerelease_length;
	while (left_cursor < left_end && right_cursor < right_end) {
		const char *left_next = memchr(left_cursor, '.', (size_t)(left_end - left_cursor));
		const char *right_next =
			memchr(right_cursor, '.', (size_t)(right_end - right_cursor));
		int comparison;

		if (left_next == NULL) {
			left_next = left_end;
		}
		if (right_next == NULL) {
			right_next = right_end;
		}
		comparison = compare_release_identifier(
			left_cursor, (size_t)(left_next - left_cursor), right_cursor,
			(size_t)(right_next - right_cursor));
		if (comparison != 0) {
			return comparison;
		}
		left_cursor = left_next == left_end ? left_end : left_next + 1;
		right_cursor = right_next == right_end ? right_end : right_next + 1;
	}
	if (left_cursor < left_end) {
		return 1;
	}
	if (right_cursor < right_end) {
		return -1;
	}
	return 0;
}

static enum otafleet_ota_validation
validate_monotonic_version_transition(const char *from_version, const char *target_version)
{
	struct release_version from;
	struct release_version target;

	if (from_version == NULL || target_version == NULL ||
	    !parse_release_version(target_version, &target)) {
		return OTAFLEET_OTA_INVALID_VERSION;
	}
	/* Bootstrap has no cloud-projected source. The durable check still uses
	 * the actual installed version before accepting the candidate. */
	if (strcmp(from_version, "unreported") == 0) {
		return OTAFLEET_OTA_VALID;
	}
	if (!parse_release_version(from_version, &from)) {
		return OTAFLEET_OTA_INVALID_VERSION;
	}
	for (size_t index = 0U; index < 3U; ++index) {
		if (target.core[index] < from.core[index]) {
			return OTAFLEET_OTA_REMOTE_DOWNGRADE;
		}
		if (target.core[index] > from.core[index]) {
			return OTAFLEET_OTA_VALID;
		}
	}
	return compare_prerelease(&target, &from) < 0 ? OTAFLEET_OTA_REMOTE_DOWNGRADE
						      : OTAFLEET_OTA_VALID;
}

enum otafleet_ota_validation otafleet_ota_validate_version_transition(const char *from_version,
								      const char *target_version)
{
	enum otafleet_ota_validation result =
		validate_monotonic_version_transition(from_version, target_version);

	/* A signed operator-selected install may move either way or reinstall.
	 * Authentication, replay and durable source binding remain mandatory.
	 * Keep the monotonic helper for unknown-source bootstrap only.
	 */
	return result == OTAFLEET_OTA_REMOTE_DOWNGRADE ? OTAFLEET_OTA_VALID : result;
}

enum otafleet_ota_validation
otafleet_ota_validate_durable_version_transition(const struct otafleet_ota_request *request,
						 const char *installed_version)
{
	struct release_version installed;

	if (request == NULL || !request_strings_are_bounded(request) ||
	    !parse_release_version(installed_version, &installed)) {
		return OTAFLEET_OTA_INVALID_VERSION;
	}
	/* Bind the signed source to local state. Bootstrap cannot name an exact
	 * source for a downgrade; wait for committed Inventory in that case. */
	if (strcmp(request->from_version, "unreported") == 0) {
		return validate_monotonic_version_transition(installed_version,
							    request->target_version);
	}
	if (strcmp(request->from_version, installed_version) != 0) {
		return OTAFLEET_OTA_INVALID_VERSION;
	}
	return otafleet_ota_validate_version_transition(installed_version, request->target_version);
}

enum otafleet_ota_validation
otafleet_ota_authorize_local_rollback(const struct otafleet_ota_local_rollback_proof *proof)
{
	const struct otafleet_ota_request *candidate;

	if (proof == NULL || !proof->candidate_failed || proof->candidate == NULL ||
	    proof->candidate_signature == NULL || proof->candidate_signature_len != 64U ||
	    proof->prior_version == NULL || proof->prior_artifact_sha256 == NULL) {
		return OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED;
	}
	candidate = proof->candidate;
	if (!request_strings_are_bounded(candidate) ||
	    !uuid(candidate->transaction_id, sizeof(candidate->transaction_id)) ||
	    !lower_hex(candidate->artifact.sha256, OTAFLEET_OTA_SHA256_HEX_LEN) ||
	    !bounded_string(proof->prior_version, OTAFLEET_OTA_VERSION_MAX, false) ||
	    !lower_hex(proof->prior_artifact_sha256, OTAFLEET_OTA_SHA256_HEX_LEN) ||
	    otafleet_ota_validate_durable_version_transition(candidate, proof->prior_version) !=
		    OTAFLEET_OTA_VALID ||
	    strcmp(candidate->artifact.sha256, proof->prior_artifact_sha256) == 0 ||
	    proof->candidate->expires_at_ms <= proof->candidate->created_at_ms ||
	    proof->candidate_armed_at_ms < proof->candidate->created_at_ms ||
	    proof->candidate_armed_at_ms >= proof->candidate->expires_at_ms ||
	    proof->candidate_failed_at_ms < proof->candidate_armed_at_ms ||
	    otafleet_ota_validate_version_transition(
		    candidate->from_version, candidate->target_version) != OTAFLEET_OTA_VALID) {
		return OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED;
	}
	return OTAFLEET_OTA_VALID;
}
static bool uuid(const char *value, size_t capacity)
{
	if (bounded_length(value, capacity) != 36U) {
		return false;
	}
	for (size_t i = 0U; i < 36U; ++i) {
		if (i == 8U || i == 13U || i == 18U || i == 23U) {
			if (value[i] != '-') {
				return false;
			}
		} else if (!((value[i] >= '0' && value[i] <= '9') ||
			     (value[i] >= 'a' && value[i] <= 'f'))) {
			return false;
		}
	}
	return value[14] >= '1' && value[14] <= '5' &&
	       (value[19] == '8' || value[19] == '9' || value[19] == 'a' || value[19] == 'b');
}

static bool safe_token(const char *value, size_t capacity)
{
	size_t length = bounded_length(value, capacity);

	if (length == 0U || length == capacity ||
	    !((value[0] >= 'a' && value[0] <= 'z') || (value[0] >= '0' && value[0] <= '9'))) {
		return false;
	}
	for (size_t i = 1U; i < length; ++i) {
		if (!((value[i] >= 'a' && value[i] <= 'z') ||
		      (value[i] >= '0' && value[i] <= '9') || value[i] == '.' || value[i] == '_' ||
		      value[i] == '-')) {
			return false;
		}
	}
	return true;
}

static bool ipv4_literal_or_cidr(const char *value)
{
	const char *cursor = value;

	for (unsigned int octet = 0U; octet < 4U; ++octet) {
		unsigned int parsed = 0U;
		unsigned int digits = 0U;

		while (*cursor >= '0' && *cursor <= '9') {
			parsed = parsed * 10U + (unsigned int)(*cursor - '0');
			++digits;
			++cursor;
			if (digits > 3U || parsed > 255U) {
				return false;
			}
		}
		if (digits == 0U) {
			return false;
		}
		if (octet < 3U) {
			if (*cursor++ != '.') {
				return false;
			}
		}
	}
	if (*cursor == '\0') {
		return true;
	}
	if (*cursor++ != '/') {
		return false;
	}
	unsigned int prefix = 0U;
	unsigned int digits = 0U;

	while (*cursor >= '0' && *cursor <= '9') {
		prefix = prefix * 10U + (unsigned int)(*cursor - '0');
		++digits;
		++cursor;
	}
	return digits > 0U && digits <= 2U && prefix <= 32U && *cursor == '\0';
}

static bool namespaced_token(const char *value, size_t capacity, const char *required_namespace,
			     bool allow_slash)
{
	const char *separator;
	size_t namespace_length;

	if (!bounded_string(value, capacity, false)) {
		return false;
	}
	separator = strchr(value, ':');
	if (separator == NULL || separator == value || separator[1] == '\0') {
		return false;
	}
	namespace_length = (size_t)(separator - value);
	if (required_namespace != NULL &&
	    (strlen(required_namespace) != namespace_length ||
	     memcmp(value, required_namespace, namespace_length) != 0)) {
		return false;
	}
	for (size_t i = 0U; i < namespace_length; ++i) {
		if (!((value[i] >= 'a' && value[i] <= 'z') || value[i] == '-')) {
			return false;
		}
	}
	if (!((separator[1] >= 'a' && separator[1] <= 'z') ||
	      (separator[1] >= '0' && separator[1] <= '9'))) {
		return false;
	}
	for (const char *cursor = separator + 1; *cursor != '\0'; ++cursor) {
		if (!((*cursor >= 'a' && *cursor <= 'z') || (*cursor >= '0' && *cursor <= '9') ||
		      *cursor == '.' || *cursor == '_' || *cursor == '-' ||
		      (allow_slash && *cursor == '/'))) {
			return false;
		}
	}
	return !ipv4_literal_or_cidr(separator + 1);
}

bool otafleet_ota_artifact_url_allowed(const char *url, const char *provisioned_host)
{
	const char *authority;
	const char *end;
	const char *colon;
	size_t host_length;
	bool has_alpha = false;

	if (url == NULL || provisioned_host == NULL || strncmp(url, "https://", 8U) != 0 ||
	    strchr(url, '#') != NULL) {
		return false;
	}
	authority = url + 8U;
	end = authority + strcspn(authority, "/?");
	colon = memchr(authority, ':', (size_t)(end - authority));
	host_length = colon == NULL ? (size_t)(end - authority) : (size_t)(colon - authority);
	if (host_length == 0U || memchr(authority, '@', host_length) != NULL ||
	    (colon != NULL && ((size_t)(end - colon) != 4U || memcmp(colon, ":443", 4U) != 0)) ||
	    strlen(provisioned_host) != host_length ||
	    memcmp(authority, provisioned_host, host_length) != 0) {
		return false;
	}
	for (size_t i = 0U; i < host_length; ++i) {
		if (authority[i] >= 'a' && authority[i] <= 'z') {
			has_alpha = true;
		} else if (!((authority[i] >= '0' && authority[i] <= '9') || authority[i] == '-' ||
			     authority[i] == '.')) {
			return false;
		}
	}
	return has_alpha && authority[0] != '.' && authority[host_length - 1U] != '.';
}

static void append_format(struct output_buffer *output, const char *format, ...)
{
	va_list args;
	int result;

	if (output->failed || output->used >= output->size) {
		output->failed = true;
		return;
	}
	va_start(args, format);
	result = vsnprintf(output->data + output->used, output->size - output->used, format, args);
	va_end(args);
	if (result < 0 || (size_t)result >= output->size - output->used) {
		output->failed = true;
		return;
	}
	output->used += (size_t)result;
}

static void append_json_string(struct output_buffer *output, const char *value, size_t capacity)
{
	size_t length = bounded_length(value, capacity);

	append_format(output, "\"");
	for (size_t i = 0U; i < length && !output->failed; ++i) {
		unsigned char character = (unsigned char)value[i];

		switch (character) {
		case '\"':
			append_format(output, "\\\"");
			break;
		case '\\':
			append_format(output, "\\\\");
			break;
		case '\b':
			append_format(output, "\\b");
			break;
		case '\f':
			append_format(output, "\\f");
			break;
		case '\n':
			append_format(output, "\\n");
			break;
		case '\r':
			append_format(output, "\\r");
			break;
		case '\t':
			append_format(output, "\\t");
			break;
		default:
			if (character < 0x20U) {
				append_format(output, "\\u%04x", character);
			} else {
				append_format(output, "%c", character);
			}
			break;
		}
	}
	append_format(output, "\"");
}

static bool route_strings_are_bounded(const struct otafleet_ota_route_snapshot *route)
{
	return bounded_string(route->route_id, sizeof(route->route_id), false) &&
	       bounded_string(route->target_node_id, sizeof(route->target_node_id), false) &&
	       bounded_string(route->executor_node_id, sizeof(route->executor_node_id), false) &&
	       bounded_string(route->route_kind, sizeof(route->route_kind), false) &&
	       bounded_string(route->transport, sizeof(route->transport), false) &&
	       bounded_string(route->profile_id, sizeof(route->profile_id), false) &&
	       bounded_string(route->profile_sha256, sizeof(route->profile_sha256), false) &&
	       bounded_string(route->resource_domain, sizeof(route->resource_domain), false) &&
	       bounded_string(route->endpoint_ref, sizeof(route->endpoint_ref), false);
}

int otafleet_ota_canonical_route(const struct otafleet_ota_route_snapshot *route, char *output,
				 size_t output_size)
{
	struct output_buffer buffer = {.data = output, .size = output_size};

	if (route == NULL || output == NULL || output_size == 0U ||
	    !route_strings_are_bounded(route)) {
		return -1;
	}
	append_format(&buffer, "{\"route_id\":");
	append_json_string(&buffer, route->route_id, sizeof(route->route_id));
	append_format(&buffer, ",\"route_version\":%llu,\"target_node_id\":",
		      (unsigned long long)route->route_version);
	append_json_string(&buffer, route->target_node_id, sizeof(route->target_node_id));
	append_format(&buffer, ",\"executor_node_id\":");
	append_json_string(&buffer, route->executor_node_id, sizeof(route->executor_node_id));
	append_format(&buffer, ",\"route_kind\":");
	append_json_string(&buffer, route->route_kind, sizeof(route->route_kind));
	append_format(&buffer, ",\"transport\":");
	append_json_string(&buffer, route->transport, sizeof(route->transport));
	append_format(&buffer, ",\"profile_id\":");
	append_json_string(&buffer, route->profile_id, sizeof(route->profile_id));
	append_format(&buffer, ",\"profile_version\":%llu,\"profile_sha256\":",
		      (unsigned long long)route->profile_version);
	append_json_string(&buffer, route->profile_sha256, sizeof(route->profile_sha256));
	append_format(&buffer, ",\"resource_domain\":");
	append_json_string(&buffer, route->resource_domain, sizeof(route->resource_domain));
	append_format(&buffer, ",\"endpoint_ref\":");
	append_json_string(&buffer, route->endpoint_ref, sizeof(route->endpoint_ref));
	append_format(&buffer, ",\"recovery_only\":%s}", route->recovery_only ? "true" : "false");
	if (buffer.failed) {
		output[0] = '\0';
		return -1;
	}
	return (int)buffer.used;
}

static bool request_strings_are_bounded(const struct otafleet_ota_request *request)
{
	return bounded_string(request->schema, sizeof(request->schema), false) &&
	       bounded_string(request->transaction_id, sizeof(request->transaction_id), false) &&
	       bounded_string(request->source, sizeof(request->source), false) &&
	       bounded_string(request->correlation_id, sizeof(request->correlation_id), false) &&
	       bounded_string(request->idempotency_key, sizeof(request->idempotency_key), false) &&
	       bounded_string(request->cursor, sizeof(request->cursor), true) &&
	       route_strings_are_bounded(&request->route) &&
	       bounded_string(request->route_sha256, sizeof(request->route_sha256), false) &&
	       bounded_string(request->request_sha256, sizeof(request->request_sha256), false) &&
	       bounded_string(request->artifact.file, sizeof(request->artifact.file), false) &&
	       bounded_string(request->artifact.sha256, sizeof(request->artifact.sha256), false) &&
	       bounded_string(request->artifact.url, sizeof(request->artifact.url), false) &&
	       bounded_string(request->from_version, sizeof(request->from_version), false) &&
	       bounded_string(request->target_version, sizeof(request->target_version), false);
}

static bool duplicate_request(const struct otafleet_ota_request *request,
			      const struct otafleet_ota_replay_state *replay)
{
	return replay != NULL &&
	       ((replay->last_transaction_id[0] != '\0' &&
		 strcmp(request->transaction_id, replay->last_transaction_id) == 0) ||
		(replay->last_idempotency_key[0] != '\0' &&
		 strcmp(request->idempotency_key, replay->last_idempotency_key) == 0));
}

static bool valid_direct_route(const struct otafleet_ota_request *request, const char *executor_id)
{
	const struct otafleet_ota_route_snapshot *route = &request->route;

	return uuid(route->route_id, sizeof(route->route_id)) && route->route_version > 0U &&
	       strcmp(route->route_kind, OTAFLEET_OTA_DIRECT_ROUTE_KIND) == 0 &&
	       strcmp(route->transport, OTAFLEET_OTA_DIRECT_TRANSPORT) == 0 &&
	       strcmp(route->target_node_id, route->executor_node_id) == 0 &&
	       strcmp(route->executor_node_id, executor_id) == 0 && !route->recovery_only &&
	       safe_token(route->profile_id, sizeof(route->profile_id)) &&
	       route->profile_version > 0U &&
	       lower_hex(route->profile_sha256, OTAFLEET_OTA_SHA256_HEX_LEN) &&
	       namespaced_token(route->resource_domain, sizeof(route->resource_domain), "https",
				true) &&
	       namespaced_token(route->endpoint_ref, sizeof(route->endpoint_ref), "device-settings",
				false) &&
	       lower_hex(request->route_sha256, OTAFLEET_OTA_SHA256_HEX_LEN) &&
	       lower_hex(request->request_sha256, OTAFLEET_OTA_SHA256_HEX_LEN);
}

enum otafleet_ota_validation otafleet_ota_validate_request(
	const struct otafleet_ota_request *request, const char *provisioned_executor_id,
	const struct otafleet_ota_replay_state *replay, int64_t trusted_now_ms,
	uint32_t secondary_slot_capacity, bool route_digest_valid, const uint8_t *signed_manifest,
	size_t signed_manifest_length, const uint8_t *signature, size_t signature_length,
	otafleet_ota_signature_verify_fn verify, void *verify_context)
{
	if (request == NULL || provisioned_executor_id == NULL || signed_manifest == NULL ||
	    signed_manifest_length == 0U || signature == NULL || verify == NULL ||
	    secondary_slot_capacity == 0U || !uuid(provisioned_executor_id, OTAFLEET_OTA_ID_MAX) ||
	    !request_strings_are_bounded(request)) {
		return OTAFLEET_OTA_INVALID_ARGUMENT;
	}
	if (strcmp(request->schema, OTAFLEET_OTA_SCHEMA) != 0 ||
	    strcmp(request->source, "cloud") != 0 ||
	    !uuid(request->transaction_id, sizeof(request->transaction_id)) ||
	    !uuid(request->correlation_id, sizeof(request->correlation_id)) ||
	    !uuid(request->idempotency_key, sizeof(request->idempotency_key))) {
		return OTAFLEET_OTA_INVALID_SCHEMA;
	}
	if (strcmp(request->route.target_node_id, provisioned_executor_id) != 0 ||
	    strcmp(request->route.executor_node_id, provisioned_executor_id) != 0) {
		return OTAFLEET_OTA_WRONG_EXECUTOR;
	}
	if (!route_digest_valid || !valid_direct_route(request, provisioned_executor_id)) {
		return OTAFLEET_OTA_INVALID_ROUTE;
	}
	if (trusted_now_ms < CLOCK_MINIMUM_TRUSTED_MS ||
	    request->created_at_ms < CLOCK_MINIMUM_TRUSTED_MS ||
	    request->expires_at_ms < CLOCK_MINIMUM_TRUSTED_MS ||
	    request->expires_at_ms <= trusted_now_ms ||
	    request->expires_at_ms <= request->created_at_ms ||
	    request->expires_at_ms - request->created_at_ms > MAX_COMMAND_LIFETIME_MS) {
		return OTAFLEET_OTA_EXPIRED;
	}
	if (request->created_at_ms > trusted_now_ms &&
	    request->created_at_ms - trusted_now_ms > MAX_CREATED_AT_FUTURE_SKEW_MS) {
		return OTAFLEET_OTA_NOT_YET_VALID;
	}
	if (duplicate_request(request, replay)) {
		return OTAFLEET_OTA_REPLAY;
	}
	if (!lower_hex(request->artifact.sha256, OTAFLEET_OTA_SHA256_HEX_LEN) ||
	    request->artifact.size == 0U || request->artifact.file[0] == '\0') {
		return OTAFLEET_OTA_INVALID_ARTIFACT;
	}
	if (strncmp(request->artifact.url, "https://", 8U) != 0 ||
	    request->artifact.url[8] == '\0') {
		return OTAFLEET_OTA_INSECURE_ARTIFACT;
	}
	if (request->artifact.size > secondary_slot_capacity) {
		return OTAFLEET_OTA_ARTIFACT_TOO_LARGE;
	}
	{
		enum otafleet_ota_validation version_validation =
			otafleet_ota_validate_version_transition(request->from_version,
								 request->target_version);

		if (version_validation != OTAFLEET_OTA_VALID) {
			return version_validation;
		}
	}
	if (signature_length != 64U || !verify(signed_manifest, signed_manifest_length, signature,
					       signature_length, verify_context)) {
		return OTAFLEET_OTA_INVALID_SIGNATURE;
	}
	return OTAFLEET_OTA_VALID;
}
