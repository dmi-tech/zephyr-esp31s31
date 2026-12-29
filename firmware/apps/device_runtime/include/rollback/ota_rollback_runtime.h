/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_ROLLBACK_RUNTIME_H_
#define OTAFLEET_ESP32S3_OTA_ROLLBACK_RUNTIME_H_

#include <stdbool.h>
#include <stdint.h>

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_rollback_runtime_initialize(void);
int otafleet_rollback_runtime_arm_downloaded_candidate(void);
int otafleet_rollback_runtime_reject_candidate(void);
int otafleet_rollback_runtime_disarm(void);
int otafleet_rollback_runtime_mark_dependency_revert(void);
int otafleet_rollback_runtime_is_disarmed(bool *is_disarmed);
int otafleet_rollback_runtime_reverted_candidate_matches(bool *matches);
int otafleet_rollback_runtime_reverted_candidate_recovery_fingerprint(
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
int otafleet_rollback_runtime_disarm_reverted_candidate(void);
int otafleet_rollback_runtime_lock_reverted_candidate(void);
int otafleet_rollback_runtime_factory_epoch_pending(bool *pending);
int otafleet_rollback_runtime_complete_factory_epoch(void);
int otafleet_rollback_runtime_record_stable_soak(void);
int otafleet_rollback_runtime_validate_manual_recovery(void);
int otafleet_rollback_runtime_mark_manual_recovery(void);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_ROLLBACK_RUNTIME_H_ */
