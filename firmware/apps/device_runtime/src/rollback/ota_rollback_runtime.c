/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <rollback/ota_crash_rollback.h>
#include <image/ota_image_fingerprint_flash.h>
#include <rollback/ota_rollback_flash.h>
#include <rollback/ota_rollback_runtime.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>

static bool fingerprints_equal(const uint8_t first[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       const uint8_t second[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t difference = 0U;

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		difference |= first[index] ^ second[index];
	}
	return difference == 0U;
}

static int read_running_layout(const struct otafleet_rollback_record *record,
			       uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t primary_area = PARTITION_ID(slot0_partition);
	uint8_t secondary_area = PARTITION_ID(slot1_partition);
	const uint8_t *expected;
	size_t retained_start;
	int result = otafleet_image_fingerprint_flash(
		primary_area, boot_get_image_start_offset(primary_area), primary);

	if (result != 0) {
		return result;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_DISARMED) {
		return -EPERM;
	}
	if (fingerprints_equal(primary, record->primary_fingerprint)) {
		expected = record->recovery_fingerprint;
	} else if (fingerprints_equal(primary, record->recovery_fingerprint)) {
		/* After native revert, slot1 retains the rejected primary role. */
		expected = record->primary_fingerprint;
	} else {
		return -ESTALE;
	}
	result =
		otafleet_image_fingerprint_flash_resolve(secondary_area, expected, &retained_start);
	if (result == 0) {
		memcpy(recovery, expected, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	}
	return result;
}

static int read_factory_layout(const struct otafleet_rollback_record *record,
			       uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	int result = read_running_layout(record, primary, recovery);

	if (result != 0) {
		return result;
	}
	return otafleet_image_fingerprint_flash(PARTITION_ID(recovery_partition), 0U, vault);
}

int otafleet_rollback_runtime_initialize(void)
{
	struct otafleet_rollback_record record;
	int result;

	/* Factory provisioning must seed both journal copies. Missing or corrupt
	 * rollback state is a security/availability fault, not permission to boot
	 * with crash recovery silently disabled.
	 */
	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	/* A valid surviving copy is an existing trust anchor, not inferred trust.
	 * Repair only the redundant copy; never synthesize a record when both are
	 * absent, corrupt or conflicting.
	 */
	return otafleet_rollback_flash_repair_redundancy();
}

int otafleet_rollback_runtime_arm_downloaded_candidate(void)
{
	struct otafleet_rollback_record record;
	uint8_t candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t primary_area = PARTITION_ID(slot0_partition);
	uint8_t secondary_area = PARTITION_ID(slot1_partition);
	int result;

	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	result = otafleet_image_fingerprint_flash(
		primary_area, boot_get_image_start_offset(primary_area), recovery);
	if (result != 0) {
		return result;
	}
	result = otafleet_image_fingerprint_flash(
		secondary_area, boot_get_image_start_offset(secondary_area), candidate);
	if (result != 0) {
		return result;
	}
	if (fingerprints_equal(candidate, recovery)) {
		/* An explicit exact-image reinstall still performs an MCUboot test
		 * swap, but it cannot truthfully arm a crash-rollback record whose
		 * candidate and recovery identities are identical. The download and
		 * signature/digest verification have already completed at this point.
		 * Disarm a stale active pair before the test swap so later reconciliation
		 * cannot quarantine the currently running known-good digest. Disarming
		 * deliberately preserves the bounded quarantine history.
		 */
		if (otafleet_rollback_disarm(&record)) {
			result = otafleet_rollback_flash_save(&record);
			if (result != 0) {
				return result;
			}
		}
		return -EEXIST;
	}
	result = otafleet_rollback_arm_candidate(&record, candidate, recovery);
	if (result == -EALREADY) {
		/* ota_crash_rollback validates that both fingerprints and the
		 * monitoring mode match exactly before returning EALREADY.
		 */
		return 0;
	}
	if (result != 0) {
		return result;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_reject_candidate(void)
{
	struct otafleet_rollback_record record;
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_reject_candidate(&record)) {
		return -EPERM;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_disarm(void)
{
	struct otafleet_rollback_record record;
	int result = otafleet_rollback_flash_load(&record);

	if (result == -ENODATA) {
		return 0;
	}
	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_disarm(&record)) {
		return 0;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_mark_dependency_revert(void)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	result = read_running_layout(&record, primary, recovery);
	if (result != 0) {
		return result;
	}
	result = otafleet_rollback_mark_dependency_revert(&record, primary, recovery);
	return result == 0 ? otafleet_rollback_flash_save(&record) : result;
}

int otafleet_rollback_runtime_is_disarmed(bool *is_disarmed)
{
	struct otafleet_rollback_record record;
	int result;

	if (is_disarmed == NULL) {
		return -EINVAL;
	}
	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	*is_disarmed = record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED;
	return 0;
}

int otafleet_rollback_runtime_reverted_candidate_matches(bool *matches)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t secondary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result;

	if (matches == NULL) {
		return -EINVAL;
	}
	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	if (record.mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		*matches = false;
		return 0;
	}
	result = otafleet_image_fingerprint_flash(
		PARTITION_ID(slot0_partition),
		boot_get_image_start_offset(PARTITION_ID(slot0_partition)), primary);
	if (result != 0) {
		return result;
	}
	/* A following download can legitimately overwrite retained LKG before
	 * its new journal pair is armed. A still-running primary is not reversed,
	 * and answering that query must not depend on the contents of slot1.
	 */
	if (fingerprints_equal(primary, record.primary_fingerprint)) {
		*matches = false;
		return 0;
	}
	if (!fingerprints_equal(primary, record.recovery_fingerprint)) {
		return -ESTALE;
	}
	result = read_running_layout(&record, primary, secondary);
	if (result != 0) {
		return result;
	}
	*matches = otafleet_rollback_reverted_layout_matches(&record, primary, secondary);
	return 0;
}

int otafleet_rollback_runtime_reverted_candidate_recovery_fingerprint(
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t secondary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result;

	if (recovery == NULL) {
		return -EINVAL;
	}
	result = otafleet_rollback_flash_load(&record);
	if (result != 0 || record.mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return result != 0 ? result : -EPERM;
	}
	result = read_running_layout(&record, primary, secondary);
	if (result != 0 ||
	    !otafleet_rollback_reverted_layout_matches(&record, primary, secondary)) {
		return result != 0 ? result : -ESTALE;
	}
	memcpy(recovery, record.recovery_fingerprint, sizeof(record.recovery_fingerprint));
	return 0;
}

int otafleet_rollback_runtime_disarm_reverted_candidate(void)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t secondary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	result = read_running_layout(&record, primary, secondary);
	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_reverted_layout_matches(&record, primary, secondary)) {
		return -ESTALE;
	}
	if (!otafleet_rollback_disarm(&record)) {
		return -EPERM;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_lock_reverted_candidate(void)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t secondary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	result = read_running_layout(&record, primary, secondary);
	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_lock_reverted_candidate(&record, primary, secondary)) {
		return -ESTALE;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_factory_epoch_pending(bool *pending)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result;

	if (pending == NULL) {
		return -EINVAL;
	}
	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	/* A valid disarmed journal has no image pair or pending factory epoch.
	 * It legitimately survives an exact-image reinstall or rejected candidate.
	 */
	if (record.mode == OTAFLEET_ROLLBACK_MODE_DISARMED) {
		*pending = false;
		return 0;
	}
	/* Query both valid journal copies before inspecting a retained image.
	 * An older factory marker must still be consumed; a fully consumed pair
	 * must allow a later download to overwrite secondary without blocking boot.
	 */
	result = otafleet_rollback_flash_factory_epoch_pending(record.primary_fingerprint,
							       record.recovery_fingerprint,
							       record.vault_fingerprint, pending);
	if (result != 0) {
		return result;
	}
	result = otafleet_image_fingerprint_flash(
		PARTITION_ID(slot0_partition),
		boot_get_image_start_offset(PARTITION_ID(slot0_partition)), primary);
	if (result != 0) {
		return result;
	}
	if (!fingerprints_equal(primary, record.primary_fingerprint) &&
	    !fingerprints_equal(primary, record.recovery_fingerprint)) {
		return -ESTALE;
	}
	if (!*pending) {
		return 0;
	}
	result = read_factory_layout(&record, primary, recovery, vault);
	if (result != 0) {
		return result;
	}
	return fingerprints_equal(primary, record.primary_fingerprint) &&
			       fingerprints_equal(recovery, record.recovery_fingerprint) &&
			       fingerprints_equal(vault, record.vault_fingerprint)
		       ? 0
		       : -ESTALE;
}

int otafleet_rollback_runtime_complete_factory_epoch(void)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result;

	result = otafleet_rollback_flash_load(&record);
	if (result != 0) {
		return result;
	}
	result = read_factory_layout(&record, primary, recovery, vault);
	if (result != 0) {
		return result;
	}
	return otafleet_rollback_flash_consume_factory_epoch(primary, recovery, vault);
}

int otafleet_rollback_runtime_record_stable_soak(void)
{
	struct otafleet_rollback_record record;
	uint32_t previous_sequence;
	int result = otafleet_rollback_flash_load(&record);

	if (result == -ENODATA) {
		return 0;
	}
	if (result != 0) {
		return result;
	}
	if (record.mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return 0;
	}
	previous_sequence = record.sequence;
	(void)otafleet_rollback_mark_stable_soak(&record);
	if (record.sequence == previous_sequence) {
		return 0;
	}
	return otafleet_rollback_flash_save(&record);
}

int otafleet_rollback_runtime_validate_manual_recovery(void)
{
	struct otafleet_rollback_record record;
	uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	if (record.mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return -EPERM;
	}
	result = read_running_layout(&record, primary, recovery);
	if (result != 0) {
		return result;
	}
	if (!fingerprints_equal(primary, record.primary_fingerprint) ||
	    !fingerprints_equal(recovery, record.recovery_fingerprint) ||
	    fingerprints_equal(primary, recovery)) {
		return -ESTALE;
	}
	return 0;
}

int otafleet_rollback_runtime_mark_manual_recovery(void)
{
	struct otafleet_rollback_record record;
	int result = otafleet_rollback_flash_load(&record);

	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_mark_manual_recovery(&record)) {
		return -EPERM;
	}
	return otafleet_rollback_flash_save(&record);
}
