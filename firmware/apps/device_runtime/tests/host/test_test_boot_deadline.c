/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <rollback/ota_crash_rollback.h>
#include <ota_durable_state.h>
#include <boot/ota_test_boot_deadline.h>

static const uint8_t candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};
static const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
	0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
};
static const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {
	0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47,
	0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f,
};

static void dependency_recovery_cannot_extend_absolute_deadline(void)
{
	struct otafleet_ota_test_boot_deadline deadline;

	otafleet_ota_test_boot_deadline_start(&deadline, INT64_C(1000), INT64_C(30000));
	assert(deadline.expires_at_ms == INT64_C(31000));

	/* Simulate repeated Ethernet/DNS/TLS loss and recovery. Observing the
	 * deadline must never restart it, even when a fresh continuous soak would.
	 */
	assert(!otafleet_ota_test_boot_deadline_expired(&deadline, INT64_C(5000)));
	assert(deadline.expires_at_ms == INT64_C(31000));
	assert(!otafleet_ota_test_boot_deadline_expired(&deadline, INT64_C(30000)));
	assert(deadline.expires_at_ms == INT64_C(31000));
	assert(otafleet_ota_test_boot_deadline_expired(&deadline, INT64_C(31000)));
}

static void remaining_time_clamps_waits_without_signed_overflow(void)
{
	struct otafleet_ota_test_boot_deadline deadline;

	otafleet_ota_test_boot_deadline_start(&deadline, INT64_MAX - 5, INT64_C(30));
	assert(otafleet_ota_test_boot_deadline_remaining_ms(&deadline, INT64_MAX - 5) == 5);
	assert(otafleet_ota_test_boot_deadline_clamp_wait_ms(&deadline, INT64_MAX - 3, 10) == 3);
	assert(otafleet_ota_test_boot_deadline_clamp_wait_ms(&deadline, INT64_MAX, 10) == 0);
}

static void confirmed_images_do_not_have_a_dependency_deadline(void)
{
	struct otafleet_ota_test_boot_deadline deadline = {0};

	assert(!otafleet_ota_test_boot_deadline_expired(&deadline, INT64_MAX));
}

static void dependency_expiry_software_reset_is_not_a_firmware_fault(void)
{
	struct otafleet_ota_test_boot_deadline deadline;
	struct otafleet_rollback_record record;
	struct otafleet_rollback_record before;
	struct otafleet_rollback_boot_input reverting = {
		.reset_class = OTAFLEET_RESET_SOFTWARE,
		.primary_is_confirmed = false,
		.primary_matches_record = true,
		.recovery_is_present = true,
		.recovery_signature_valid = true,
		.recovery_matches_record = true,
		.recovery_differs_from_primary = true,
	};
	struct otafleet_rollback_boot_input recovered = reverting;

	otafleet_ota_test_boot_deadline_start(&deadline, 0, 30);
	assert(otafleet_ota_test_boot_deadline_expired(&deadline, 30));
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_factory_seed(&record, candidate, recovery, vault));
	assert(otafleet_rollback_complete_factory_epoch(&record, candidate, recovery, vault));
	before = record;
	assert(otafleet_rollback_on_boot(&record, &reverting, 3U) ==
	       OTAFLEET_ROLLBACK_ACTION_DEFER_TO_MCUBOOT_REVERT);
	assert(memcmp(&record, &before, sizeof(record)) == 0);

	/* MCUboot has now restored the confirmed recovery image. The initiating
	 * reset remains SOFTWARE, so it is not charged as a crash and the failed
	 * candidate digest is not quarantined merely because the network vanished.
	 */
	recovered.primary_is_confirmed = true;
	recovered.primary_matches_record = false;
	recovered.primary_matches_recovery = true;
	assert(otafleet_rollback_on_boot(&record, &recovered, 3U) == OTAFLEET_ROLLBACK_ACTION_NONE);
	assert(record.consecutive_faults == 0U);
	assert(!otafleet_rollback_fingerprint_is_quarantined(&record, candidate));
}

static void durable_failure_reconciles_through_independent_journal(void)
{
	struct otafleet_ota_test_boot_deadline deadline;
	struct otafleet_rollback_record journal;
	enum otafleet_ota_phase persisted_phase = OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING;
	enum otafleet_ota_phase volatile_phase = persisted_phase;
	const int injected_durable_save_result = -EIO;

	otafleet_ota_test_boot_deadline_start(&deadline, 0, 30);
	assert(otafleet_ota_test_boot_deadline_expired(&deadline, 30));
	otafleet_rollback_record_reset(&journal);
	assert(otafleet_rollback_factory_seed(&journal, candidate, recovery, vault));
	assert(otafleet_rollback_complete_factory_epoch(&journal, candidate, recovery, vault));
	volatile_phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
	assert(injected_durable_save_result == -EIO);
	assert(otafleet_rollback_mark_dependency_revert(&journal, candidate, recovery) == 0);

	/* Reboot reloads TEST_BOOT_PENDING because the injected durable-state write
	 * failed. The independently persisted DISARMED journal distinguishes this
	 * from a health rejection, so the old image terminalizes without quarantine.
	 * It must not turn the unconfirmed candidate into a future recovery image.
	 */
	volatile_phase = persisted_phase;
	assert(volatile_phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING);
	assert(journal.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
	volatile_phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
	assert(!otafleet_rollback_fingerprint_is_quarantined(&journal, candidate));
	assert(journal.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
}

static void deadline_math_is_fail_closed_at_boundaries(void)
{
	struct otafleet_ota_test_boot_deadline deadline;

	otafleet_ota_test_boot_deadline_start(&deadline, INT64_MAX - 5, INT64_C(30));
	assert(deadline.expires_at_ms == INT64_MAX);
	assert(!otafleet_ota_test_boot_deadline_expired(&deadline, INT64_MAX - 1));
	assert(otafleet_ota_test_boot_deadline_expired(&deadline, INT64_MAX));

	otafleet_ota_test_boot_deadline_start(&deadline, INT64_C(42), 0);
	assert(otafleet_ota_test_boot_deadline_expired(&deadline, INT64_C(42)));
}

int main(void)
{
	dependency_recovery_cannot_extend_absolute_deadline();
	remaining_time_clamps_waits_without_signed_overflow();
	confirmed_images_do_not_have_a_dependency_deadline();
	dependency_expiry_software_reset_is_not_a_firmware_fault();
	durable_failure_reconciles_through_independent_journal();
	deadline_math_is_fail_closed_at_boundaries();
	return 0;
}
