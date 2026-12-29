/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <rollback/ota_rollback_journal.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>

#define OTAFLEET_ROLLBACK_LEGACY_SCHEMA_V4 4U
#define OTAFLEET_ROLLBACK_LEGACY_V4_SIZE   224U

struct rollback_record_header {
	uint32_t magic;
	uint16_t schema;
	uint16_t size;
};

static int read_records(const struct otafleet_rollback_journal_ops *ops, void *context,
			struct otafleet_rollback_record records[2])
{
	int result;

	for (unsigned int slot = 0U; slot < 2U; ++slot) {
		result = ops->read(context, slot, 0U, &records[slot], sizeof(records[slot]));
		if (result != 0) {
			return result;
		}
	}
	return 0;
}

static bool legacy_v4_record_is_present(const struct otafleet_rollback_record *record)
{
	struct rollback_record_header header;

	/* Read the frozen prefix with memcpy so this check is independent of the
	 * current record alignment and never interprets legacy identities as a
	 * schema-5 trust anchor. A recognizable, even torn, v4 record requires an
	 * authenticated factory migration; it is not equivalent to erased media.
	 */
	memcpy(&header, record, sizeof(header));
	return header.magic == OTAFLEET_ROLLBACK_MAGIC &&
	       header.schema == OTAFLEET_ROLLBACK_LEGACY_SCHEMA_V4 &&
	       header.size == OTAFLEET_ROLLBACK_LEGACY_V4_SIZE;
}

static bool legacy_v4_media_is_present(const struct otafleet_rollback_record records[2])
{
	return legacy_v4_record_is_present(&records[0]) || legacy_v4_record_is_present(&records[1]);
}

/* Conflicting valid anchors must survive all failed save attempts intact.
 * Only erased media may be initialized without an independent factory reset.
 */
static int untrusted_media_error(const struct otafleet_rollback_record records[2])
{
	if (legacy_v4_media_is_present(records)) {
		return -EPROTONOSUPPORT;
	}
	const uint8_t *bytes = (const uint8_t *)records;
	for (size_t index = 0U; index < sizeof(*records) * 2U; ++index) {
		if (bytes[index] != 0xffU) {
			return -EBADMSG;
		}
	}
	return -ENODATA;
}

static bool journal_ops_valid(const struct otafleet_rollback_journal_ops *ops)
{
	return ops != NULL && ops->read != NULL && ops->erase != NULL && ops->write != NULL;
}

int otafleet_rollback_journal_load(const struct otafleet_rollback_journal_ops *ops, void *context,
				   struct otafleet_rollback_record *record)
{
	struct otafleet_rollback_record records[2];
	const struct otafleet_rollback_record *newest;
	int result;

	if (!journal_ops_valid(ops) || record == NULL) {
		return -EINVAL;
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	newest = otafleet_rollback_select_newest(&records[0], &records[1]);
	if (newest == NULL) {
		return untrusted_media_error(records);
	}
	*record = *newest;
	return 0;
}

int otafleet_rollback_journal_save(const struct otafleet_rollback_journal_ops *ops, void *context,
				   const struct otafleet_rollback_record *record)
{
	struct otafleet_rollback_record records[2];
	struct otafleet_rollback_record verify;
	const struct otafleet_rollback_record *newest;
	unsigned int target;
	int result;

	if (!journal_ops_valid(ops) || !otafleet_rollback_record_is_valid(record)) {
		return -EINVAL;
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	newest = otafleet_rollback_select_newest(&records[0], &records[1]);
	if (newest == NULL) {
		result = untrusted_media_error(records);
		if (result != -ENODATA) {
			return result;
		}
		/* Both record regions are erased; initialize one copy only. */
		result = ops->erase(context, 0U);
		if (result != 0) {
			return result;
		}
		target = 0U;
	} else {
		if (!otafleet_rollback_sequence_is_newer(record->sequence, newest->sequence)) {
			return -EALREADY;
		}
		target = newest == &records[0] ? 1U : 0U;
		result = ops->erase(context, target);
		if (result != 0) {
			return result;
		}
	}
	result = ops->write(context, target, 0U, record, sizeof(*record));
	if (result != 0) {
		return result;
	}
	result = ops->read(context, target, 0U, &verify, sizeof(verify));
	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_record_is_valid(&verify) ||
	    memcmp(&verify, record, sizeof(verify)) != 0) {
		return -EIO;
	}
	return 0;
}

int otafleet_rollback_journal_repair_redundancy(const struct otafleet_rollback_journal_ops *ops,
						void *context)
{
	struct otafleet_rollback_record records[2];
	struct otafleet_rollback_record repaired;
	const struct otafleet_rollback_record *newest;
	bool first_valid;
	bool second_valid;
	int result;

	if (!journal_ops_valid(ops)) {
		return -EINVAL;
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	newest = otafleet_rollback_select_newest(&records[0], &records[1]);
	if (newest == NULL) {
		return untrusted_media_error(records);
	}
	first_valid = otafleet_rollback_record_is_valid(&records[0]);
	second_valid = otafleet_rollback_record_is_valid(&records[1]);
	if (first_valid && second_valid) {
		return 0;
	}
	repaired = *newest;
	++repaired.sequence;
	otafleet_rollback_record_seal(&repaired);
	return otafleet_rollback_journal_save(ops, context, &repaired);
}

static bool
factory_epoch_pending_in_records(const struct otafleet_rollback_record records[2],
				 const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				 const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				 const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_factory_epoch_is_pending(&records[0], primary, recovery, vault) ||
	       otafleet_rollback_factory_epoch_is_pending(&records[1], primary, recovery, vault);
}

static bool monitoring_pair_matches(const struct otafleet_rollback_record *record,
				    const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_record_is_valid(record) &&
	       record->mode == OTAFLEET_ROLLBACK_MODE_MONITORING &&
	       record->consecutive_faults == 0U && record->stable_votes == 0U &&
	       record->automatic_attempts == 0U &&
	       memcmp(record->primary_fingerprint, primary, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE) ==
		       0 &&
	       memcmp(record->recovery_fingerprint, recovery, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE) ==
		       0 &&
	       memcmp(record->vault_fingerprint, vault, OTAFLEET_ROLLBACK_FINGERPRINT_SIZE) == 0;
}

int otafleet_rollback_journal_factory_epoch_pending(
	const struct otafleet_rollback_journal_ops *ops, void *context,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], bool *pending)
{
	struct otafleet_rollback_record records[2];
	int result;

	if (!journal_ops_valid(ops) || primary == NULL || recovery == NULL || vault == NULL ||
	    pending == NULL) {
		return -EINVAL;
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	if (otafleet_rollback_select_newest(&records[0], &records[1]) == NULL) {
		return untrusted_media_error(records);
	}
	*pending = factory_epoch_pending_in_records(records, primary, recovery, vault);
	return 0;
}

int otafleet_rollback_journal_consume_factory_epoch(
	const struct otafleet_rollback_journal_ops *ops, void *context,
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	struct otafleet_rollback_record records[2];
	struct otafleet_rollback_record consumed;
	const struct otafleet_rollback_record *newest;
	int result;

	if (!journal_ops_valid(ops) || primary == NULL || recovery == NULL || vault == NULL) {
		return -EINVAL;
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	if (otafleet_rollback_select_newest(&records[0], &records[1]) == NULL &&
	    legacy_v4_media_is_present(records)) {
		return -EPROTONOSUPPORT;
	}
	if (!factory_epoch_pending_in_records(records, primary, recovery, vault)) {
		return -ESTALE;
	}
	newest = otafleet_rollback_select_newest(&records[0], &records[1]);
	if (!monitoring_pair_matches(newest, primary, recovery, vault)) {
		return -ESTALE;
	}
	consumed = *newest;
	if (otafleet_rollback_factory_epoch_is_pending(&consumed, primary, recovery, vault)) {
		if (!otafleet_rollback_complete_factory_epoch(&consumed, primary, recovery,
							      vault)) {
			return -ESTALE;
		}
	} else {
		++consumed.sequence;
		otafleet_rollback_record_seal(&consumed);
	}
	result = otafleet_rollback_journal_save(ops, context, &consumed);
	if (result != 0) {
		return result;
	}

	/* A factory image seeds both copies with the one-shot marker. A second
	 * verified write is mandatory so corruption of the newest copy cannot
	 * resurrect the older marker after the factory reset was consumed.
	 */
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	if (factory_epoch_pending_in_records(records, primary, recovery, vault)) {
		newest = otafleet_rollback_select_newest(&records[0], &records[1]);
		if (!monitoring_pair_matches(newest, primary, recovery, vault) ||
		    otafleet_rollback_factory_epoch_is_pending(newest, primary, recovery, vault)) {
			return -ESTALE;
		}
		consumed = *newest;
		++consumed.sequence;
		otafleet_rollback_record_seal(&consumed);
		result = otafleet_rollback_journal_save(ops, context, &consumed);
		if (result != 0) {
			return result;
		}
	}
	result = read_records(ops, context, records);
	if (result != 0) {
		return result;
	}
	if (!otafleet_rollback_record_is_valid(&records[0]) ||
	    !otafleet_rollback_record_is_valid(&records[1]) ||
	    factory_epoch_pending_in_records(records, primary, recovery, vault)) {
		return -EIO;
	}
	return 0;
}
