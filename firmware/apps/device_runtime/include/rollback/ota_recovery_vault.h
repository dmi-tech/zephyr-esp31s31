/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_RECOVERY_VAULT_H_
#define OTAFLEET_ESP32S3_OTA_RECOVERY_VAULT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_recovery_vault_status {
	bool present;
	bool signature_valid;
	bool physically_protected;
	bool matches_record;
	bool differs_from_primary;
	uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
};

int otafleet_recovery_vault_inspect(const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    struct otafleet_recovery_vault_status *status);

int otafleet_recovery_vault_restore_secondary(
	size_t secondary_start, const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);

bool otafleet_recovery_secondary_signature_valid(size_t secondary_start);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_RECOVERY_VAULT_H_ */
