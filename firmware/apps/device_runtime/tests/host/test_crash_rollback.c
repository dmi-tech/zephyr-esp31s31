/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <rollback/ota_crash_rollback.h>

static const uint8_t candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};
static const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
	0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
};
static const uint8_t next_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
	0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
};
static const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
	0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
};

static void make_fingerprint(uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], uint8_t seed)
{
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		fingerprint[index] = (uint8_t)(seed + index);
	}
}

static struct otafleet_rollback_boot_input boot_input(enum otafleet_reset_class reset_class)
{
	struct otafleet_rollback_boot_input input = {
		.reset_class = reset_class,
		.primary_is_confirmed = true,
		.primary_matches_record = true,
		.primary_matches_recovery = false,
		.recovery_is_present = true,
		.recovery_signature_valid = true,
		.recovery_matches_record = true,
		.recovery_differs_from_primary = true,
	};

	return input;
}

static struct otafleet_rollback_record armed(void)
{
	struct otafleet_rollback_record record;

	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, candidate, recovery, vault));
	assert(otafleet_rollback_complete_factory_epoch(&record, candidate, recovery, vault));
	assert(otafleet_rollback_record_is_valid(&record));
	return record;
}

static void test_record_validation_and_journal_selection(void)
{
	struct otafleet_rollback_record first = armed();
	struct otafleet_rollback_record second = first;
	const struct otafleet_rollback_record *selected;

	second.sequence = first.sequence + 1U;
	otafleet_rollback_record_seal(&second);
	selected = otafleet_rollback_select_newest(&first, &second);
	assert(selected == &second);

	second.crc32 ^= UINT32_C(0x80000000);
	assert(!otafleet_rollback_record_is_valid(&second));
	assert(otafleet_rollback_select_newest(&first, &second) == &first);

	first.crc32 ^= 1U;
	assert(otafleet_rollback_select_newest(&first, &second) == NULL);

	assert(otafleet_rollback_sequence_is_newer(0U, UINT32_MAX));
	assert(!otafleet_rollback_sequence_is_newer(UINT32_MAX, 0U));

	/* Two independently valid records with one sequence but different state
	 * are ambiguous and must fail closed rather than pick by array order.
	 */
	first = armed();
	second = first;
	second.consecutive_faults = 1U;
	otafleet_rollback_record_seal(&second);
	assert(otafleet_rollback_select_newest(&first, &second) == NULL);

	/* Serial-number arithmetic cannot order values exactly half a uint32
	 * range apart. Treat that state as corrupt instead of choosing by slot.
	 */
	first = armed();
	second = first;
	second.sequence = first.sequence + UINT32_C(0x80000000);
	otafleet_rollback_record_seal(&second);
	assert(otafleet_rollback_select_newest(&first, &second) == NULL);
}

static void test_record_modes_have_canonical_invariants(void)
{
	struct otafleet_rollback_record record;

	otafleet_rollback_record_reset(&record);
	record.primary_fingerprint[0] = 1U;
	otafleet_rollback_record_seal(&record);
	assert(!otafleet_rollback_record_is_valid(&record));

	record = armed();
	record.mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING;
	memcpy(record.quarantined_fingerprints[0], candidate, sizeof(candidate));
	record.quarantine_count = 1U;
	record.quarantine_next = 1U;
	record.automatic_attempts = 0U;
	otafleet_rollback_record_seal(&record);
	assert(!otafleet_rollback_record_is_valid(&record));
}

static void test_arm_rejects_unsafe_recovery(void)
{
	struct otafleet_rollback_record record;
	uint8_t empty[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {0};

	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_arm_candidate(&record, candidate, candidate) != 0);
	assert(otafleet_rollback_arm_candidate(&record, empty, recovery) != 0);
	assert(otafleet_rollback_arm_candidate(&record, candidate, empty) != 0);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
}

static void test_arm_exact_candidate_is_idempotent(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_record before = record;

	assert(otafleet_rollback_arm_candidate(&record, candidate, recovery) == -EALREADY);
	assert(memcmp(&record, &before, sizeof(record)) == 0);
}

static void test_native_mcuboot_revert_always_wins(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	input.primary_is_confirmed = false;
	assert(otafleet_rollback_on_boot(&record, &input, 3U) ==
	       OTAFLEET_ROLLBACK_ACTION_DEFER_TO_MCUBOOT_REVERT);
	assert(record.consecutive_faults == 0U);
}

static void test_dependency_revert_marker_is_non_quarantining_and_boot_safe(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_SOFTWARE);

	assert(otafleet_rollback_mark_dependency_revert(&record, candidate, recovery) == 0);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
	assert(!otafleet_rollback_fingerprint_is_quarantined(&record, candidate));

	input.primary_is_confirmed = false;
	assert(otafleet_rollback_on_boot(&record, &input, 3U) ==
	       OTAFLEET_ROLLBACK_ACTION_DEFER_TO_MCUBOOT_REVERT);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);

	input.primary_is_confirmed = true;
	assert(otafleet_rollback_on_boot(&record, &input, 3U) == OTAFLEET_ROLLBACK_ACTION_NONE);
	assert(!otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
}

static void test_dependency_revert_stays_disarmed_until_a_new_candidate(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input crash;

	assert(otafleet_rollback_mark_dependency_revert(&record, candidate, recovery) == 0);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
	assert(!otafleet_rollback_fingerprint_is_quarantined(&record, candidate));

	/* The unconfirmed candidate may itself have broken networking. Never reuse
	 * it as automatic recovery for the restored image without a third known-good
	 * slot. Crash-loop recovery therefore remains safely disarmed.
	 */
	crash = boot_input(OTAFLEET_RESET_WATCHDOG);
	assert(otafleet_rollback_on_boot(&record, &crash, 2U) == OTAFLEET_ROLLBACK_ACTION_NONE);
	assert(!otafleet_rollback_mark_manual_recovery(&record));

	/* A later independently verified candidate can arm normal protection using
	 * the restored confirmed image as its known-good recovery.
	 */
	assert(otafleet_rollback_arm_candidate(&record, next_candidate, recovery) == 0);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
}

static void test_only_firmware_fault_resets_count(void)
{
	static const enum otafleet_reset_class ignored[] = {
		OTAFLEET_RESET_UNKNOWN,  OTAFLEET_RESET_POWER_ON, OTAFLEET_RESET_PIN,
		OTAFLEET_RESET_SOFTWARE, OTAFLEET_RESET_BROWNOUT, OTAFLEET_RESET_SECURITY,
	};
	struct otafleet_rollback_record record = armed();

	for (size_t i = 0U; i < sizeof(ignored) / sizeof(ignored[0]); ++i) {
		struct otafleet_rollback_boot_input input = boot_input(ignored[i]);

		assert(otafleet_rollback_on_boot(&record, &input, 3U) ==
		       OTAFLEET_ROLLBACK_ACTION_NONE);
		assert(record.consecutive_faults == 0U);
	}
	for (size_t i = 0U; i < 2U; ++i) {
		struct otafleet_rollback_boot_input input =
			boot_input(i == 0U ? OTAFLEET_RESET_WATCHDOG : OTAFLEET_RESET_CPU_LOCKUP);

		assert(otafleet_rollback_on_boot(&record, &input, 3U) ==
		       OTAFLEET_ROLLBACK_ACTION_PERSIST);
	}
	assert(record.consecutive_faults == 2U);
}

static void test_threshold_requires_safe_recovery(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	assert(otafleet_rollback_on_boot(&record, &input, 2U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	input.recovery_signature_valid = false;
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
	assert(record.consecutive_faults == 2U);

	input.recovery_signature_valid = true;
	input.recovery_matches_record = false;
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE);
	input.recovery_matches_record = true;
	input.recovery_differs_from_primary = false;
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE);
	input.recovery_differs_from_primary = true;
	input.recovery_is_present = false;
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE);
}

static void test_recovery_safety_matrix_fails_closed(void)
{
	for (unsigned int mask = 0U; mask < 16U; ++mask) {
		struct otafleet_rollback_record record = armed();
		struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);
		bool all_safe = mask == 15U;
		enum otafleet_rollback_action action;

		input.recovery_is_present = (mask & 1U) != 0U;
		input.recovery_signature_valid = (mask & 2U) != 0U;
		input.recovery_matches_record = (mask & 4U) != 0U;
		input.recovery_differs_from_primary = (mask & 8U) != 0U;
		action = otafleet_rollback_on_boot(&record, &input, 1U);
		assert(action == (all_safe ? OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY
					   : OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE));
		assert((record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING) == all_safe);
	}
}

static void test_stale_record_never_counts_or_rolls_back_unrelated_image(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	input.primary_matches_record = false;
	for (size_t i = 0U; i < 10U; ++i) {
		assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
		       OTAFLEET_ROLLBACK_ACTION_NONE);
	}
	assert(record.consecutive_faults == 0U);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
}

static void test_automatic_rollback_is_one_way_and_quarantines_candidate(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	assert(otafleet_rollback_on_boot(&record, &input, 2U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING);
	assert(record.automatic_attempts == 1U);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));

	/* A failed/invalid swap remains locked pending; it is never allowed to
	 * reinterpret the quarantined candidate as a recovery image.
	 */
	assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
	       OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE);
	input.primary_matches_record = false;
	input.primary_matches_recovery = true;
	assert(otafleet_rollback_on_boot(&record, &input, 2U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED);
	for (size_t i = 0U; i < 8U; ++i) {
		assert(otafleet_rollback_on_boot(&record, &input, 2U) ==
		       OTAFLEET_ROLLBACK_ACTION_NONE);
	}
}

static void test_quarantined_digest_cannot_be_rearmed(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);
	struct otafleet_rollback_record before;

	assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
	       OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY);
	input.primary_matches_record = false;
	input.primary_matches_recovery = true;
	assert(otafleet_rollback_on_boot(&record, &input, 1U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED);

	before = record;
	assert(otafleet_rollback_arm_candidate(&record, candidate, recovery) == -EKEYREJECTED);
	assert(memcmp(&record, &before, sizeof(record)) == 0);

	/* A genuinely new signed candidate may proceed, while the last rejected
	 * digest remains quarantined throughout its monitoring window.
	 */
	assert(otafleet_rollback_arm_candidate(&record, next_candidate, recovery) == 0);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
	assert(otafleet_rollback_record_is_valid(&record));
}

static void test_rejected_test_boot_is_quarantined(void)
{
	struct otafleet_rollback_record record = armed();

	assert(otafleet_rollback_reject_candidate(&record));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
	assert(otafleet_rollback_record_is_valid(&record));
	assert(otafleet_rollback_arm_candidate(&record, candidate, recovery) == -EKEYREJECTED);
}

static void test_reversed_layout_power_cut_locks_candidate(void)
{
	struct otafleet_rollback_record record = armed();

	/* Model power loss after MCUboot's permanent-swap trailer was written but
	 * before RECOVERY_PENDING reached either journal copy. On the next boot the
	 * exact fingerprint-bound layout is reversed while the record is stale.
	 */
	assert(otafleet_rollback_lock_reverted_candidate(&record, recovery, candidate));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED);
	assert(record.automatic_attempts == OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
	assert(otafleet_rollback_record_is_valid(&record));

	/* Re-delivering the same bad digest cannot restart a recovery ping-pong. */
	assert(otafleet_rollback_arm_candidate(&record, candidate, recovery) == -EKEYREJECTED);
	assert(!otafleet_rollback_lock_reverted_candidate(&record, recovery, candidate));
}

static void test_factory_epoch_requires_exact_normal_layout(void)
{
	struct otafleet_rollback_record record;

	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, candidate, recovery, vault));
	assert(otafleet_rollback_record_is_valid(&record));
	assert(otafleet_rollback_factory_epoch_is_pending(&record, candidate, recovery, vault));
	assert(!otafleet_rollback_factory_epoch_is_pending(&record, recovery, candidate, vault));
	assert(!otafleet_rollback_complete_factory_epoch(&record, recovery, candidate, vault));
	assert(otafleet_rollback_complete_factory_epoch(&record, candidate, recovery, vault));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
	assert(record.consecutive_faults == 0U);
	assert(record.stable_votes == 0U);
	for (size_t index = 0U; index < sizeof(record.reserved); ++index) {
		assert(record.reserved[index] == 0U);
	}
	assert(otafleet_rollback_record_is_valid(&record));
}

static void test_quarantine_ring_blocks_multi_image_ping_pong(void)
{
	struct otafleet_rollback_record record;
	uint8_t rejected[OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY][OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t fresh[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, next_candidate, recovery, vault));
	assert(otafleet_rollback_complete_factory_epoch(&record, next_candidate, recovery, vault));
	assert(otafleet_rollback_disarm(&record));
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY; ++index) {
		make_fingerprint(rejected[index], (uint8_t)(0x40U + index * 0x10U));
		assert(otafleet_rollback_arm_candidate(&record, rejected[index], recovery) == 0);
		assert(otafleet_rollback_reject_candidate(&record));
	}
	assert(record.quarantine_count == OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY);
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY; ++index) {
		assert(otafleet_rollback_fingerprint_is_quarantined(&record, rejected[index]));
		assert(otafleet_rollback_arm_candidate(&record, rejected[index], recovery) ==
		       -EKEYREJECTED);
	}
	make_fingerprint(fresh, 0x90U);
	assert(otafleet_rollback_arm_candidate(&record, fresh, recovery) == 0);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, rejected[0]));
}

static void test_authenticated_manual_rollback_uses_same_one_way_lock(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_SOFTWARE);

	assert(otafleet_rollback_mark_manual_recovery(&record));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING);
	assert(record.automatic_attempts == OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS);
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
	assert(!otafleet_rollback_mark_manual_recovery(&record));

	input.primary_matches_record = false;
	input.primary_matches_recovery = true;
	assert(otafleet_rollback_on_boot(&record, &input, 3U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED);
}

static void test_stable_soak_decays_old_faults_without_disarming_protection(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	assert(otafleet_rollback_on_boot(&record, &input, 3U) == OTAFLEET_ROLLBACK_ACTION_PERSIST);
	assert(!otafleet_rollback_mark_stable_soak(&record));
	assert(record.consecutive_faults == 1U);
	assert(otafleet_rollback_mark_stable_soak(&record));
	assert(record.consecutive_faults == 0U);
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_MONITORING);
}

static void test_stable_soak_does_not_wear_flash_without_faults(void)
{
	struct otafleet_rollback_record record = armed();
	uint32_t sequence = record.sequence;

	assert(!otafleet_rollback_mark_stable_soak(&record));
	assert(record.sequence == sequence);
	assert(record.stable_votes == 0U);
	assert(record.consecutive_faults == 0U);
}

static void test_counter_saturates_and_zero_threshold_uses_default(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);

	input.recovery_is_present = false;
	for (unsigned int i = 0U; i < 300U; ++i) {
		(void)otafleet_rollback_on_boot(&record, &input, 0U);
	}
	assert(record.consecutive_faults == UINT8_MAX);
}

static void test_disarm_clears_active_state_but_preserves_quarantine(void)
{
	struct otafleet_rollback_record record = armed();
	struct otafleet_rollback_boot_input input = boot_input(OTAFLEET_RESET_WATCHDOG);
	uint32_t old_sequence = record.sequence;

	assert(otafleet_rollback_on_boot(&record, &input, 1U) ==
	       OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY);
	old_sequence = record.sequence;
	assert(otafleet_rollback_disarm(&record));
	assert(record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
	assert(record.sequence == old_sequence + 1U);
	assert(record.consecutive_faults == 0U);
	assert(record.automatic_attempts == 0U);
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		assert(record.primary_fingerprint[index] == 0U);
		assert(record.recovery_fingerprint[index] == 0U);
	}
	assert(otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
	assert(otafleet_rollback_record_is_valid(&record));
	assert(!otafleet_rollback_disarm(&record));
}

int main(void)
{
	test_record_validation_and_journal_selection();
	test_record_modes_have_canonical_invariants();
	test_arm_rejects_unsafe_recovery();
	test_arm_exact_candidate_is_idempotent();
	test_native_mcuboot_revert_always_wins();
	test_dependency_revert_marker_is_non_quarantining_and_boot_safe();
	test_dependency_revert_stays_disarmed_until_a_new_candidate();
	test_only_firmware_fault_resets_count();
	test_threshold_requires_safe_recovery();
	test_recovery_safety_matrix_fails_closed();
	test_stale_record_never_counts_or_rolls_back_unrelated_image();
	test_automatic_rollback_is_one_way_and_quarantines_candidate();
	test_quarantined_digest_cannot_be_rearmed();
	test_rejected_test_boot_is_quarantined();
	test_reversed_layout_power_cut_locks_candidate();
	test_factory_epoch_requires_exact_normal_layout();
	test_quarantine_ring_blocks_multi_image_ping_pong();
	test_authenticated_manual_rollback_uses_same_one_way_lock();
	test_stable_soak_decays_old_faults_without_disarming_protection();
	test_stable_soak_does_not_wear_flash_without_faults();
	test_counter_saturates_and_zero_threshold_uses_default();
	test_disarm_clears_active_state_but_preserves_quarantine();
	return 0;
}
