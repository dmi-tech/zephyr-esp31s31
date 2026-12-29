/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <rollback/ota_crash_rollback.h>

static void fingerprint(uint8_t value[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], uint8_t seed)
{
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		value[index] = (uint8_t)(seed + index);
	}
}

static void test_factory_seeds_immutable_third_identity(void)
{
	struct otafleet_rollback_record record;
	uint8_t active[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t fallback[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	fingerprint(active, 0x10U);
	fingerprint(fallback, 0x40U);
	fingerprint(recovery, 0x80U);
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, active, fallback, recovery));
	assert(record.schema == 5U);
	assert(memcmp(record.primary_fingerprint, active, sizeof(active)) == 0);
	assert(memcmp(record.recovery_fingerprint, fallback, sizeof(fallback)) == 0);
	assert(memcmp(record.vault_fingerprint, recovery, sizeof(recovery)) == 0);
	assert(otafleet_rollback_record_is_valid(&record));
}

static void test_candidate_arm_never_changes_vault_identity(void)
{
	struct otafleet_rollback_record record;
	uint8_t active[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t fallback[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t vault_before[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	fingerprint(active, 0x10U);
	fingerprint(candidate, 0x40U);
	fingerprint(fallback, 0x60U);
	fingerprint(recovery, 0x80U);
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, active, fallback, recovery));
	memcpy(vault_before, record.vault_fingerprint, sizeof(vault_before));
	assert(otafleet_rollback_complete_factory_epoch(&record, active, fallback, recovery));
	assert(otafleet_rollback_arm_candidate(&record, candidate, active) == 0);
	assert(memcmp(record.primary_fingerprint, candidate, sizeof(candidate)) == 0);
	assert(memcmp(record.recovery_fingerprint, active, sizeof(active)) == 0);
	assert(memcmp(record.vault_fingerprint, vault_before, sizeof(vault_before)) == 0);

	assert(otafleet_rollback_reject_candidate(&record));
	assert(memcmp(record.vault_fingerprint, vault_before, sizeof(vault_before)) == 0);
}

static void test_corrupt_or_missing_fallback_requests_vault_copy(void)
{
	struct otafleet_rollback_record record;
	struct otafleet_rollback_boot_input input = {0};
	uint8_t active[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t fallback[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	fingerprint(active, 0x10U);
	fingerprint(fallback, 0x40U);
	fingerprint(recovery, 0x80U);
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, active, fallback, recovery));
	assert(otafleet_rollback_complete_factory_epoch(&record, active, fallback, recovery));
	input.reset_class = OTAFLEET_RESET_WATCHDOG;
	input.primary_is_confirmed = true;
	input.primary_matches_record = true;
	input.vault_is_present = true;
	input.vault_signature_valid = true;
	input.vault_physically_protected = true;
	input.vault_matches_record = true;
	input.vault_differs_from_primary = true;
	assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
	       OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING);
	assert(otafleet_rollback_mark_vault_copied(&record));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_VAULT_STAGED);

	input.recovery_is_present = true;
	input.recovery_signature_valid = true;
	input.recovery_matches_record = true;
	input.recovery_differs_from_primary = true;
	assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
	       OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_VAULT_STAGED);
	assert(otafleet_rollback_mark_recovery_pending(&record));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING);
}

static void test_vault_copy_resume_is_idempotent(void)
{
	struct otafleet_rollback_record record;
	struct otafleet_rollback_boot_input input = {0};
	uint8_t active[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t fallback[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	fingerprint(active, 0x10U);
	fingerprint(fallback, 0x40U);
	fingerprint(recovery, 0x80U);
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, active, fallback, recovery));
	assert(otafleet_rollback_complete_factory_epoch(&record, active, fallback, recovery));
	input.primary_is_confirmed = true;
	input.vault_is_present = true;
	input.vault_signature_valid = true;
	input.vault_physically_protected = true;
	input.vault_matches_record = true;
	input.vault_differs_from_primary = true;
	record.mode = OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING;
	record.automatic_attempts = OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS;
	memcpy(record.quarantined_fingerprints[0], active, sizeof(active));
	record.quarantine_count = 1U;
	record.quarantine_next = 1U;
	otafleet_rollback_record_seal(&record);
	assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
	       OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING);
}

static void test_vault_must_match_all_fail_closed_inputs(void)
{
	for (unsigned int mask = 0U; mask < 32U; ++mask) {
		struct otafleet_rollback_record record;
		struct otafleet_rollback_boot_input input = {0};
		uint8_t active[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
		uint8_t fallback[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
		uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

		fingerprint(active, 0x10U);
		fingerprint(fallback, 0x40U);
		fingerprint(recovery, 0x80U);
		otafleet_rollback_record_reset(&record);
		assert(otafleet_rollback_factory_seed(&record, active, fallback, recovery));
		assert(otafleet_rollback_complete_factory_epoch(&record, active, fallback,
								recovery));
		input.reset_class = OTAFLEET_RESET_WATCHDOG;
		input.primary_is_confirmed = true;
		input.primary_matches_record = true;
		input.vault_is_present = (mask & 1U) != 0U;
		input.vault_signature_valid = (mask & 2U) != 0U;
		input.vault_matches_record = (mask & 4U) != 0U;
		input.vault_differs_from_primary = (mask & 8U) != 0U;
		input.vault_physically_protected = (mask & 16U) != 0U;
		assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
		       (mask == 31U ? OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY
				    : OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE));
	}
}

int main(void)
{
	test_factory_seeds_immutable_third_identity();
	test_candidate_arm_never_changes_vault_identity();
	test_corrupt_or_missing_fallback_requests_vault_copy();
	test_vault_copy_resume_is_idempotent();
	test_vault_must_match_all_fail_closed_inputs();
	return 0;
}
