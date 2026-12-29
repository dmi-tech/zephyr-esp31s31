/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_RECOVERY_POLICY_H_
#define OTAFLEET_ESP32S3_OTA_RECOVERY_POLICY_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTAFLEET_RECOVERY_LINE_MAX          512U
#define OTAFLEET_RECOVERY_UUID_MAX          37U
#define OTAFLEET_RECOVERY_SIGNATURE_B64_MAX 89U
#define OTAFLEET_RECOVERY_SIGNED_MAX        384U

enum otafleet_recovery_action {
	OTAFLEET_RECOVERY_ACTION_NONE = 0,
	OTAFLEET_RECOVERY_ACTION_HEALTH,
	OTAFLEET_RECOVERY_ACTION_REBOOT,
	OTAFLEET_RECOVERY_ACTION_ROLLBACK,
};

struct otafleet_recovery_command {
	enum otafleet_recovery_action action;
	char executor_id[OTAFLEET_RECOVERY_UUID_MAX];
	char request_id[OTAFLEET_RECOVERY_UUID_MAX];
	uint64_t sequence;
	int64_t issued_at_ms;
	int64_t expires_at_ms;
	char signature_base64[OTAFLEET_RECOVERY_SIGNATURE_B64_MAX];
	uint8_t signed_payload[OTAFLEET_RECOVERY_SIGNED_MAX];
	size_t signed_payload_length;
};

int otafleet_recovery_parse_command(const uint8_t *line, size_t line_length,
				    struct otafleet_recovery_command *command);
int otafleet_recovery_validate_window(const struct otafleet_recovery_command *command,
				      const char *expected_executor_id, uint64_t last_sequence,
				      int64_t current_time_ms);
const char *otafleet_recovery_action_name(enum otafleet_recovery_action action);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_RECOVERY_POLICY_H_ */
