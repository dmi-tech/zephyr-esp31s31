/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_recovery_policy.h>

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define RECOVERY_SCHEMA            "EFREC1"
#define RECOVERY_FIELD_COUNT       8U
#define RECOVERY_MAX_CLOCK_SKEW_MS INT64_C(30000)
#define RECOVERY_MAX_LIFETIME_MS   INT64_C(120000)

static bool uuid_is_canonical(const char *value)
{
	if (value == NULL || strlen(value) != 36U) {
		return false;
	}
	for (size_t index = 0U; index < 36U; ++index) {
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

static int parse_uint64(const char *text, uint64_t *output)
{
	char *end = NULL;
	unsigned long long value;

	errno = 0;
	value = strtoull(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0') {
		return -EINVAL;
	}
	*output = (uint64_t)value;
	return 0;
}

static int parse_int64_positive(const char *text, int64_t *output)
{
	uint64_t value;
	int result = parse_uint64(text, &value);

	if (result != 0 || value > INT64_MAX) {
		return -EINVAL;
	}
	*output = (int64_t)value;
	return 0;
}

static enum otafleet_recovery_action parse_action(const char *value)
{
	if (strcmp(value, "health") == 0) {
		return OTAFLEET_RECOVERY_ACTION_HEALTH;
	}
	if (strcmp(value, "reboot") == 0) {
		return OTAFLEET_RECOVERY_ACTION_REBOOT;
	}
	if (strcmp(value, "rollback") == 0) {
		return OTAFLEET_RECOVERY_ACTION_ROLLBACK;
	}
	return OTAFLEET_RECOVERY_ACTION_NONE;
}

int otafleet_recovery_parse_command(const uint8_t *line, size_t line_length,
				    struct otafleet_recovery_command *command)
{
	char work[OTAFLEET_RECOVERY_LINE_MAX];
	char *fields[RECOVERY_FIELD_COUNT];
	char *cursor;
	char *separator;
	size_t field_count = 0U;
	size_t signed_length = 0U;

	if (line == NULL || command == NULL || line_length == 0U || line_length >= sizeof(work)) {
		return -EINVAL;
	}
	if (line[line_length - 1U] == '\n') {
		--line_length;
	}
	if (line_length > 0U && line[line_length - 1U] == '\r') {
		--line_length;
	}
	if (line_length == 0U || memchr(line, '\0', line_length) != NULL ||
	    memchr(line, '\n', line_length) != NULL || memchr(line, '\r', line_length) != NULL) {
		return -EBADMSG;
	}
	memcpy(work, line, line_length);
	work[line_length] = '\0';
	memset(command, 0, sizeof(*command));
	cursor = work;
	while (field_count < RECOVERY_FIELD_COUNT) {
		fields[field_count++] = cursor;
		separator = strchr(cursor, '|');
		if (separator == NULL) {
			break;
		}
		if (field_count == RECOVERY_FIELD_COUNT) {
			return -EBADMSG;
		}
		if (field_count == RECOVERY_FIELD_COUNT - 1U) {
			signed_length = (size_t)(separator - work);
		}
		*separator = '\0';
		cursor = separator + 1;
	}
	if (field_count != RECOVERY_FIELD_COUNT || signed_length == 0U ||
	    signed_length > sizeof(command->signed_payload) ||
	    strcmp(fields[0], RECOVERY_SCHEMA) != 0) {
		return -EBADMSG;
	}
	command->action = parse_action(fields[1]);
	if (command->action == OTAFLEET_RECOVERY_ACTION_NONE || !uuid_is_canonical(fields[2]) ||
	    !uuid_is_canonical(fields[3]) || parse_uint64(fields[4], &command->sequence) != 0 ||
	    parse_int64_positive(fields[5], &command->issued_at_ms) != 0 ||
	    parse_int64_positive(fields[6], &command->expires_at_ms) != 0 ||
	    command->sequence == 0U || strlen(fields[7]) != 88U) {
		return -EBADMSG;
	}
	(void)memcpy(command->executor_id, fields[2], sizeof(command->executor_id));
	(void)memcpy(command->request_id, fields[3], sizeof(command->request_id));
	(void)memcpy(command->signature_base64, fields[7], 88U);
	command->signature_base64[88] = '\0';
	memcpy(command->signed_payload, line, signed_length);
	command->signed_payload_length = signed_length;
	return 0;
}

int otafleet_recovery_validate_window(const struct otafleet_recovery_command *command,
				      const char *expected_executor_id, uint64_t last_sequence,
				      int64_t current_time_ms)
{
	if (command == NULL || expected_executor_id == NULL ||
	    strcmp(command->executor_id, expected_executor_id) != 0) {
		return -EACCES;
	}
	if (command->sequence <= last_sequence) {
		return -EALREADY;
	}
	if (current_time_ms <= 0 || command->issued_at_ms <= 0 ||
	    command->expires_at_ms <= command->issued_at_ms ||
	    command->expires_at_ms - command->issued_at_ms > RECOVERY_MAX_LIFETIME_MS ||
	    (command->issued_at_ms > current_time_ms &&
	     command->issued_at_ms - current_time_ms > RECOVERY_MAX_CLOCK_SKEW_MS) ||
	    command->expires_at_ms < current_time_ms) {
		return -ETIME;
	}
	return 0;
}

const char *otafleet_recovery_action_name(enum otafleet_recovery_action action)
{
	switch (action) {
	case OTAFLEET_RECOVERY_ACTION_HEALTH:
		return "health";
	case OTAFLEET_RECOVERY_ACTION_REBOOT:
		return "reboot";
	case OTAFLEET_RECOVERY_ACTION_ROLLBACK:
		return "rollback";
	case OTAFLEET_RECOVERY_ACTION_NONE:
	default:
		return "none";
	}
}
