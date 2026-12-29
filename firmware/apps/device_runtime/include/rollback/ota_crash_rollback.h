/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_CRASH_ROLLBACK_H_
#define OTAFLEET_ESP32S3_OTA_CRASH_ROLLBACK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTAFLEET_ROLLBACK_MAGIC                   UINT32_C(0x45465242)
#define OTAFLEET_ROLLBACK_SCHEMA                  5U
#define OTAFLEET_ROLLBACK_FINGERPRINT_SIZE        32U
#define OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY     4U
#define OTAFLEET_ROLLBACK_DEFAULT_FAULT_THRESHOLD 3U
#define OTAFLEET_ROLLBACK_STABLE_VOTES_REQUIRED   2U
#define OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS  1U
#define OTAFLEET_ROLLBACK_FACTORY_EPOCH_TAG       "DMI-FCTY1"

enum otafleet_rollback_mode {
	OTAFLEET_ROLLBACK_MODE_DISARMED = 0,
	OTAFLEET_ROLLBACK_MODE_MONITORING,
	OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING,
	OTAFLEET_ROLLBACK_MODE_VAULT_STAGED,
	OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING,
	OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED,
};

enum otafleet_reset_class {
	OTAFLEET_RESET_UNKNOWN = 0,
	OTAFLEET_RESET_POWER_ON,
	OTAFLEET_RESET_PIN,
	OTAFLEET_RESET_SOFTWARE,
	OTAFLEET_RESET_BROWNOUT,
	OTAFLEET_RESET_WATCHDOG,
	OTAFLEET_RESET_CPU_LOCKUP,
	OTAFLEET_RESET_SECURITY,
};

enum otafleet_rollback_action {
	OTAFLEET_ROLLBACK_ACTION_NONE = 0,
	OTAFLEET_ROLLBACK_ACTION_PERSIST,
	OTAFLEET_ROLLBACK_ACTION_DEFER_TO_MCUBOOT_REVERT,
	OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY,
	OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY,
	OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE,
};

struct otafleet_rollback_record {
	uint32_t magic;
	uint16_t schema;
	uint16_t size;
	uint32_t sequence;
	uint32_t crc32;
	uint8_t mode;
	uint8_t consecutive_faults;
	uint8_t stable_votes;
	uint8_t automatic_attempts;
	uint8_t primary_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t vault_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t quarantined_fingerprints[OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY]
					[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t quarantine_count;
	uint8_t quarantine_next;
	uint8_t reserved[10];
};

struct otafleet_rollback_boot_input {
	enum otafleet_reset_class reset_class;
	bool primary_is_confirmed;
	bool primary_matches_record;
	bool primary_matches_recovery;
	bool recovery_is_present;
	bool recovery_signature_valid;
	bool recovery_matches_record;
	bool recovery_differs_from_primary;
	bool vault_is_present;
	bool vault_signature_valid;
	bool vault_physically_protected;
	bool vault_matches_record;
	bool vault_differs_from_primary;
};

void otafleet_rollback_record_reset(struct otafleet_rollback_record *record);
void otafleet_rollback_record_seal(struct otafleet_rollback_record *record);
bool otafleet_rollback_record_is_valid(const struct otafleet_rollback_record *record);
bool otafleet_rollback_factory_seed(struct otafleet_rollback_record *record,
				    const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_sequence_is_newer(uint32_t candidate, uint32_t reference);
const struct otafleet_rollback_record *
otafleet_rollback_select_newest(const struct otafleet_rollback_record *first,
				const struct otafleet_rollback_record *second);
int otafleet_rollback_arm_candidate(
	struct otafleet_rollback_record *record,
	const uint8_t primary_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_fingerprint_is_quarantined(
	const struct otafleet_rollback_record *record,
	const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_reject_candidate(struct otafleet_rollback_record *record);
bool otafleet_rollback_disarm(struct otafleet_rollback_record *record);
int otafleet_rollback_mark_dependency_revert(
	struct otafleet_rollback_record *record,
	const uint8_t running_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t known_good_recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_reverted_layout_matches(
	const struct otafleet_rollback_record *record,
	const uint8_t restored_primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t reverted_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_lock_reverted_candidate(
	struct otafleet_rollback_record *record,
	const uint8_t restored_primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t reverted_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_factory_epoch_is_pending(
	const struct otafleet_rollback_record *record,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_complete_factory_epoch(
	struct otafleet_rollback_record *record,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);
bool otafleet_rollback_mark_manual_recovery(struct otafleet_rollback_record *record);
bool otafleet_rollback_mark_vault_copied(struct otafleet_rollback_record *record);
bool otafleet_rollback_mark_recovery_pending(struct otafleet_rollback_record *record);
enum otafleet_rollback_action
otafleet_rollback_on_boot(struct otafleet_rollback_record *record,
			  const struct otafleet_rollback_boot_input *input,
			  uint8_t fault_threshold);
bool otafleet_rollback_mark_stable_soak(struct otafleet_rollback_record *record);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_CRASH_ROLLBACK_H_ */
