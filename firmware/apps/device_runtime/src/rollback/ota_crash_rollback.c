/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <rollback/ota_crash_rollback.h>

#include <errno.h>
#include <limits.h>
#include <string.h>

static uint32_t rollback_crc32(const struct otafleet_rollback_record *record)
{
	struct otafleet_rollback_record copy = *record;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	copy.crc32 = 0U;
	for (size_t index = 0U; index < sizeof(copy); ++index) {
		crc ^= bytes[index];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static bool fingerprint_is_empty(const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t aggregate = 0U;

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		aggregate |= fingerprint[index];
	}
	return aggregate == 0U;
}

static bool bytes_are_zero(const uint8_t *bytes, size_t length)
{
	uint8_t aggregate = 0U;

	for (size_t index = 0U; index < length; ++index) {
		aggregate |= bytes[index];
	}
	return aggregate == 0U;
}

static bool factory_epoch_tag_matches(const uint8_t *bytes, size_t length)
{
	static const uint8_t tag[] = OTAFLEET_ROLLBACK_FACTORY_EPOCH_TAG;

	return length == sizeof(tag) && memcmp(bytes, tag, sizeof(tag)) == 0;
}

static bool fingerprints_equal(const uint8_t first[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       const uint8_t second[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t difference = 0U;

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		difference |= first[index] ^ second[index];
	}
	return difference == 0U;
}

static bool
fingerprint_is_quarantined_raw(const struct otafleet_rollback_record *record,
			       const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	for (size_t index = 0U; index < record->quarantine_count; ++index) {
		if (fingerprints_equal(record->quarantined_fingerprints[index], fingerprint)) {
			return true;
		}
	}
	return false;
}

static bool quarantine_layout_is_valid(const struct otafleet_rollback_record *record)
{
	if (record->quarantine_count > OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY ||
	    record->quarantine_next >= OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY ||
	    (record->quarantine_count < OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY &&
	     record->quarantine_next != record->quarantine_count)) {
		return false;
	}
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY; ++index) {
		bool should_be_populated = index < record->quarantine_count;

		if (fingerprint_is_empty(record->quarantined_fingerprints[index]) ==
		    should_be_populated) {
			return false;
		}
		for (size_t other = index + 1U;
		     should_be_populated && other < record->quarantine_count; ++other) {
			if (fingerprints_equal(record->quarantined_fingerprints[index],
					       record->quarantined_fingerprints[other])) {
				return false;
			}
		}
	}
	return true;
}

static bool
otafleet_rollback_quarantine_add(struct otafleet_rollback_record *record,
				 const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	size_t destination;

	if (fingerprint_is_quarantined_raw(record, fingerprint)) {
		return false;
	}
	destination = record->quarantine_next;
	memcpy(record->quarantined_fingerprints[destination], fingerprint,
	       OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	if (record->quarantine_count < OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY) {
		++record->quarantine_count;
		record->quarantine_next =
			record->quarantine_count == OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY
				? 0U
				: record->quarantine_count;
	} else {
		record->quarantine_next =
			(uint8_t)((destination + 1U) % OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY);
	}
	return true;
}

static void advance_and_seal(struct otafleet_rollback_record *record)
{
	++record->sequence;
	otafleet_rollback_record_seal(record);
}

void otafleet_rollback_record_reset(struct otafleet_rollback_record *record)
{
	if (record == NULL) {
		return;
	}
	memset(record, 0, sizeof(*record));
	record->magic = OTAFLEET_ROLLBACK_MAGIC;
	record->schema = OTAFLEET_ROLLBACK_SCHEMA;
	record->size = (uint16_t)sizeof(*record);
	record->sequence = 1U;
	record->mode = OTAFLEET_ROLLBACK_MODE_DISARMED;
	otafleet_rollback_record_seal(record);
}

void otafleet_rollback_record_seal(struct otafleet_rollback_record *record)
{
	if (record == NULL) {
		return;
	}
	record->crc32 = 0U;
	record->crc32 = rollback_crc32(record);
}

bool otafleet_rollback_record_is_valid(const struct otafleet_rollback_record *record)
{
	bool factory_epoch;

	if (record == NULL || record->magic != OTAFLEET_ROLLBACK_MAGIC ||
	    record->schema != OTAFLEET_ROLLBACK_SCHEMA || record->size != sizeof(*record) ||
	    record->mode > OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED ||
	    record->automatic_attempts > OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS ||
	    !quarantine_layout_is_valid(record) || record->crc32 != rollback_crc32(record)) {
		return false;
	}
	factory_epoch = factory_epoch_tag_matches(record->reserved, sizeof(record->reserved));
	if (!factory_epoch && !bytes_are_zero(record->reserved, sizeof(record->reserved))) {
		return false;
	}
	if (factory_epoch && (record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING ||
			      record->consecutive_faults != 0U || record->stable_votes != 0U ||
			      record->automatic_attempts != 0U || record->quarantine_count != 0U ||
			      record->quarantine_next != 0U)) {
		return false;
	}
	if (!fingerprint_is_empty(record->vault_fingerprint) &&
	    fingerprint_is_quarantined_raw(record, record->vault_fingerprint)) {
		return false;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_DISARMED) {
		return record->consecutive_faults == 0U && record->stable_votes == 0U &&
		       record->automatic_attempts == 0U &&
		       fingerprint_is_empty(record->primary_fingerprint) &&
		       fingerprint_is_empty(record->recovery_fingerprint);
	}
	if (fingerprint_is_empty(record->primary_fingerprint) ||
	    fingerprint_is_empty(record->recovery_fingerprint) ||
	    fingerprint_is_empty(record->vault_fingerprint) ||
	    fingerprints_equal(record->primary_fingerprint, record->recovery_fingerprint)) {
		return false;
	}
	if ((record->mode == OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING ||
	     record->mode == OTAFLEET_ROLLBACK_MODE_VAULT_STAGED ||
	     record->mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING ||
	     record->mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED) &&
	    (!fingerprint_is_quarantined_raw(record, record->primary_fingerprint) ||
	     record->automatic_attempts != OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS)) {
		return false;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_MONITORING &&
	    (record->automatic_attempts != 0U ||
	     fingerprint_is_quarantined_raw(record, record->primary_fingerprint) ||
	     (record->consecutive_faults == 0U && record->stable_votes != 0U) ||
	     record->stable_votes >= OTAFLEET_ROLLBACK_STABLE_VOTES_REQUIRED)) {
		return false;
	}
	if (fingerprint_is_quarantined_raw(record, record->recovery_fingerprint)) {
		return false;
	}
	return true;
}

bool otafleet_rollback_factory_seed(struct otafleet_rollback_record *record,
				    const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	static const uint8_t factory_tag[] = OTAFLEET_ROLLBACK_FACTORY_EPOCH_TAG;

	if (record == NULL || primary == NULL || recovery == NULL || vault == NULL ||
	    fingerprint_is_empty(primary) || fingerprint_is_empty(recovery) ||
	    fingerprint_is_empty(vault) || fingerprints_equal(primary, recovery) ||
	    fingerprints_equal(primary, vault) || fingerprints_equal(recovery, vault)) {
		return false;
	}
	memset(record, 0, sizeof(*record));
	record->magic = OTAFLEET_ROLLBACK_MAGIC;
	record->schema = OTAFLEET_ROLLBACK_SCHEMA;
	record->size = (uint16_t)sizeof(*record);
	record->sequence = 2U;
	record->mode = OTAFLEET_ROLLBACK_MODE_MONITORING;
	memcpy(record->primary_fingerprint, primary, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	memcpy(record->recovery_fingerprint, recovery, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	memcpy(record->vault_fingerprint, vault, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	memcpy(record->reserved, factory_tag, sizeof(factory_tag));
	otafleet_rollback_record_seal(record);
	return otafleet_rollback_record_is_valid(record);
}

bool otafleet_rollback_fingerprint_is_quarantined(
	const struct otafleet_rollback_record *record,
	const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_record_is_valid(record) && fingerprint != NULL &&
	       !fingerprint_is_empty(fingerprint) &&
	       fingerprint_is_quarantined_raw(record, fingerprint);
}

bool otafleet_rollback_sequence_is_newer(uint32_t candidate, uint32_t reference)
{
	uint32_t distance = candidate - reference;

	return distance != 0U && distance < UINT32_C(0x80000000);
}

const struct otafleet_rollback_record *
otafleet_rollback_select_newest(const struct otafleet_rollback_record *first,
				const struct otafleet_rollback_record *second)
{
	bool first_valid = otafleet_rollback_record_is_valid(first);
	bool second_valid = otafleet_rollback_record_is_valid(second);
	bool first_newer;
	bool second_newer;

	if (!first_valid) {
		return second_valid ? second : NULL;
	}
	if (!second_valid) {
		return first;
	}
	if (first->sequence == second->sequence) {
		return memcmp(first, second, sizeof(*first)) == 0 ? first : NULL;
	}
	first_newer = otafleet_rollback_sequence_is_newer(first->sequence, second->sequence);
	second_newer = otafleet_rollback_sequence_is_newer(second->sequence, first->sequence);
	if (first_newer == second_newer) {
		return NULL;
	}
	return second_newer ? second : first;
}

int otafleet_rollback_arm_candidate(
	struct otafleet_rollback_record *record,
	const uint8_t primary_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	if (!otafleet_rollback_record_is_valid(record) || primary_fingerprint == NULL ||
	    recovery_fingerprint == NULL || fingerprint_is_empty(primary_fingerprint) ||
	    fingerprint_is_empty(recovery_fingerprint) ||
	    fingerprints_equal(primary_fingerprint, recovery_fingerprint) ||
	    fingerprint_is_empty(record->vault_fingerprint) ||
	    fingerprints_equal(primary_fingerprint, record->vault_fingerprint)) {
		return -EINVAL;
	}
	/* Keep the last bootloader-rejected digest across later OTA attempts. A
	 * control-plane replay of that exact image must not reopen a rollback loop.
	 */
	if (fingerprint_is_quarantined_raw(record, primary_fingerprint) ||
	    fingerprint_is_quarantined_raw(record, recovery_fingerprint)) {
		return -EKEYREJECTED;
	}
	/* Retrying phase 3 after a lost durable-state write must not rewrite the
	 * two-copy journal or reset fault evidence.  EALREADY is returned only
	 * for the exact monitoring pair; callers must not generalize it to a
	 * different candidate, recovery image, or recovery mode.
	 */
	if (record->mode == OTAFLEET_ROLLBACK_MODE_MONITORING &&
	    fingerprints_equal(record->primary_fingerprint, primary_fingerprint) &&
	    fingerprints_equal(record->recovery_fingerprint, recovery_fingerprint)) {
		return -EALREADY;
	}
	record->mode = OTAFLEET_ROLLBACK_MODE_MONITORING;
	record->consecutive_faults = 0U;
	record->stable_votes = 0U;
	record->automatic_attempts = 0U;
	memcpy(record->primary_fingerprint, primary_fingerprint,
	       OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	memcpy(record->recovery_fingerprint, recovery_fingerprint,
	       OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	advance_and_seal(record);
	return 0;
}

bool otafleet_rollback_reject_candidate(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return false;
	}
	(void)otafleet_rollback_quarantine_add(record, record->primary_fingerprint);
	record->mode = OTAFLEET_ROLLBACK_MODE_DISARMED;
	record->consecutive_faults = 0U;
	record->stable_votes = 0U;
	record->automatic_attempts = 0U;
	memset(record->primary_fingerprint, 0, sizeof(record->primary_fingerprint));
	memset(record->recovery_fingerprint, 0, sizeof(record->recovery_fingerprint));
	advance_and_seal(record);
	return true;
}

bool otafleet_rollback_disarm(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode == OTAFLEET_ROLLBACK_MODE_DISARMED) {
		return false;
	}
	record->mode = OTAFLEET_ROLLBACK_MODE_DISARMED;
	record->consecutive_faults = 0U;
	record->stable_votes = 0U;
	record->automatic_attempts = 0U;
	memset(record->primary_fingerprint, 0, sizeof(record->primary_fingerprint));
	memset(record->recovery_fingerprint, 0, sizeof(record->recovery_fingerprint));
	advance_and_seal(record);
	return true;
}

int otafleet_rollback_mark_dependency_revert(
	struct otafleet_rollback_record *record,
	const uint8_t running_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t known_good_recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	if (!otafleet_rollback_record_is_valid(record) || running_candidate == NULL ||
	    known_good_recovery == NULL || record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING ||
	    !fingerprints_equal(record->primary_fingerprint, running_candidate) ||
	    !fingerprints_equal(record->recovery_fingerprint, known_good_recovery)) {
		return -ESTALE;
	}
	return otafleet_rollback_disarm(record) ? 0 : -EPERM;
}

bool otafleet_rollback_reverted_layout_matches(
	const struct otafleet_rollback_record *record,
	const uint8_t restored_primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t reverted_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_record_is_valid(record) && restored_primary != NULL &&
	       reverted_candidate != NULL && record->mode == OTAFLEET_ROLLBACK_MODE_MONITORING &&
	       fingerprints_equal(record->primary_fingerprint, reverted_candidate) &&
	       fingerprints_equal(record->recovery_fingerprint, restored_primary);
}

bool otafleet_rollback_lock_reverted_candidate(
	struct otafleet_rollback_record *record,
	const uint8_t restored_primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t reverted_candidate[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	if (!otafleet_rollback_reverted_layout_matches(record, restored_primary,
						       reverted_candidate)) {
		return false;
	}
	/* The exact fingerprint-bound reversed layout proves that MCUboot already
	 * restored the known-good image. This can occur after power loss between
	 * trailer and journal writes; quarantine the displaced candidate and close
	 * the automatic recovery path before it can be delivered again.
	 */
	(void)otafleet_rollback_quarantine_add(record, record->primary_fingerprint);
	record->mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED;
	record->consecutive_faults = 0U;
	record->stable_votes = 0U;
	record->automatic_attempts = OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS;
	advance_and_seal(record);
	return true;
}

bool otafleet_rollback_factory_epoch_is_pending(
	const struct otafleet_rollback_record *record,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_record_is_valid(record) && primary != NULL && recovery != NULL &&
	       vault != NULL && record->mode == OTAFLEET_ROLLBACK_MODE_MONITORING &&
	       factory_epoch_tag_matches(record->reserved, sizeof(record->reserved)) &&
	       fingerprints_equal(record->primary_fingerprint, primary) &&
	       fingerprints_equal(record->recovery_fingerprint, recovery) &&
	       fingerprints_equal(record->vault_fingerprint, vault);
}

bool otafleet_rollback_complete_factory_epoch(
	struct otafleet_rollback_record *record,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	if (!otafleet_rollback_factory_epoch_is_pending(record, primary, recovery, vault)) {
		return false;
	}
	memset(record->reserved, 0, sizeof(record->reserved));
	advance_and_seal(record);
	return true;
}

bool otafleet_rollback_mark_manual_recovery(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return false;
	}
	record->mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING;
	record->stable_votes = 0U;
	record->automatic_attempts = OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS;
	(void)otafleet_rollback_quarantine_add(record, record->primary_fingerprint);
	advance_and_seal(record);
	return true;
}

bool otafleet_rollback_mark_vault_copied(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode != OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING) {
		return false;
	}
	memcpy(record->recovery_fingerprint, record->vault_fingerprint,
	       OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
	record->mode = OTAFLEET_ROLLBACK_MODE_VAULT_STAGED;
	advance_and_seal(record);
	return true;
}

bool otafleet_rollback_mark_recovery_pending(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode != OTAFLEET_ROLLBACK_MODE_VAULT_STAGED) {
		return false;
	}
	record->mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING;
	advance_and_seal(record);
	return true;
}

static bool reset_is_firmware_fault(enum otafleet_reset_class reset_class)
{
	return reset_class == OTAFLEET_RESET_WATCHDOG || reset_class == OTAFLEET_RESET_CPU_LOCKUP;
}

enum otafleet_rollback_action
otafleet_rollback_on_boot(struct otafleet_rollback_record *record,
			  const struct otafleet_rollback_boot_input *input, uint8_t fault_threshold)
{
	bool recovery_is_safe;
	bool vault_is_safe;

	if (!otafleet_rollback_record_is_valid(record) || input == NULL) {
		return OTAFLEET_ROLLBACK_ACTION_NONE;
	}
	if (!input->primary_is_confirmed) {
		return OTAFLEET_ROLLBACK_ACTION_DEFER_TO_MCUBOOT_REVERT;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING) {
		if (!input->primary_matches_recovery) {
			return OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE;
		}
		record->mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_LOCKED;
		advance_and_seal(record);
		return OTAFLEET_ROLLBACK_ACTION_PERSIST;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING) {
		vault_is_safe = input->vault_is_present && input->vault_signature_valid &&
				input->vault_physically_protected && input->vault_matches_record &&
				input->vault_differs_from_primary;
		return vault_is_safe ? OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY
				     : OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE;
	}
	if (record->mode == OTAFLEET_ROLLBACK_MODE_VAULT_STAGED) {
		recovery_is_safe = input->recovery_is_present && input->recovery_signature_valid &&
				   input->recovery_matches_record &&
				   input->recovery_differs_from_primary;
		return recovery_is_safe ? OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY
					: OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE;
	}
	if (record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING ||
	    !reset_is_firmware_fault(input->reset_class)) {
		return OTAFLEET_ROLLBACK_ACTION_NONE;
	}
	/* A journal can survive a physical factory flash. Never attribute a reset
	 * from an unrelated primary image to the candidate named by the record.
	 */
	if (!input->primary_matches_record) {
		return OTAFLEET_ROLLBACK_ACTION_NONE;
	}
	if (record->consecutive_faults < UINT8_MAX) {
		++record->consecutive_faults;
	}
	record->stable_votes = 0U;
	advance_and_seal(record);
	if (fault_threshold == 0U) {
		fault_threshold = OTAFLEET_ROLLBACK_DEFAULT_FAULT_THRESHOLD;
	}
	if (record->consecutive_faults < fault_threshold) {
		return OTAFLEET_ROLLBACK_ACTION_PERSIST;
	}
	recovery_is_safe = input->recovery_is_present && input->recovery_signature_valid &&
			   input->recovery_matches_record && input->recovery_differs_from_primary &&
			   record->automatic_attempts < OTAFLEET_ROLLBACK_MAX_AUTOMATIC_ATTEMPTS;
	if (!recovery_is_safe) {
		vault_is_safe = input->vault_is_present && input->vault_signature_valid &&
				input->vault_physically_protected && input->vault_matches_record &&
				input->vault_differs_from_primary;
		if (!vault_is_safe) {
			return OTAFLEET_ROLLBACK_ACTION_RECOVERY_UNAVAILABLE;
		}
		record->mode = OTAFLEET_ROLLBACK_MODE_VAULT_COPY_PENDING;
		record->automatic_attempts++;
		(void)otafleet_rollback_quarantine_add(record, record->primary_fingerprint);
		advance_and_seal(record);
		return OTAFLEET_ROLLBACK_ACTION_COPY_IMMUTABLE_RECOVERY;
	}
	record->mode = OTAFLEET_ROLLBACK_MODE_RECOVERY_PENDING;
	record->automatic_attempts++;
	(void)otafleet_rollback_quarantine_add(record, record->primary_fingerprint);
	advance_and_seal(record);
	return OTAFLEET_ROLLBACK_ACTION_SCHEDULE_PERMANENT_RECOVERY;
}

bool otafleet_rollback_mark_stable_soak(struct otafleet_rollback_record *record)
{
	if (!otafleet_rollback_record_is_valid(record) ||
	    record->mode != OTAFLEET_ROLLBACK_MODE_MONITORING) {
		return false;
	}
	/* Stable votes only decay a previously observed crash sequence.  Avoid
	 * consuming flash endurance when there is no fault state to clear.
	 */
	if (record->consecutive_faults == 0U) {
		return false;
	}
	if (record->stable_votes < UINT8_MAX) {
		++record->stable_votes;
	}
	if (record->stable_votes >= OTAFLEET_ROLLBACK_STABLE_VOTES_REQUIRED) {
		record->consecutive_faults = 0U;
		record->stable_votes = 0U;
		advance_and_seal(record);
		return true;
	}
	advance_and_seal(record);
	return false;
}
