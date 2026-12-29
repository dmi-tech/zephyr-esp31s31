/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <rollback/ota_crash_rollback.h>
#include <rollback/ota_rollback_journal.h>

#define SLOT_SIZE              4096U
#define LEGACY_ROLLBACK_SCHEMA 4U

struct legacy_rollback_record_v4 {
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
	uint8_t quarantined_fingerprints[OTAFLEET_ROLLBACK_QUARANTINE_CAPACITY]
					[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t quarantine_count;
	uint8_t quarantine_next;
	uint8_t reserved[10];
};

_Static_assert(sizeof(struct legacy_rollback_record_v4) == 224U,
	       "schema-4 rollback record ABI changed");

struct fake_flash {
	uint8_t slots[2][SLOT_SIZE];
	int fail_erase_slot;
	int fail_write_slot;
	int fail_read_slot;
	size_t partial_write;
	int operations;
	int cut_after;
};

static int completed_operation(struct fake_flash *flash)
{
	return ++flash->operations == flash->cut_after ? -EIO : 0;
}

static int fake_read(void *context, unsigned int slot, size_t offset, void *data, size_t length)
{
	struct fake_flash *flash = context;

	if (slot >= 2U || offset > SLOT_SIZE || length > SLOT_SIZE - offset) {
		return -EINVAL;
	}
	if ((int)slot == flash->fail_read_slot) {
		return -EIO;
	}
	memcpy(data, &flash->slots[slot][offset], length);
	return completed_operation(flash);
}

static int fake_erase(void *context, unsigned int slot)
{
	struct fake_flash *flash = context;

	if (slot >= 2U) {
		return -EINVAL;
	}
	if ((int)slot == flash->fail_erase_slot) {
		return -EIO;
	}
	memset(flash->slots[slot], 0xff, SLOT_SIZE);
	return completed_operation(flash);
}

static int fake_write(void *context, unsigned int slot, size_t offset, const void *data,
		      size_t length)
{
	struct fake_flash *flash = context;
	size_t actual = length;

	if (slot >= 2U || offset > SLOT_SIZE || length > SLOT_SIZE - offset) {
		return -EINVAL;
	}
	if ((int)slot == flash->fail_write_slot) {
		if (flash->partial_write < actual) {
			actual = flash->partial_write;
		}
		memcpy(&flash->slots[slot][offset], data, actual);
		return -EIO;
	}
	memcpy(&flash->slots[slot][offset], data, length);
	return completed_operation(flash);
}

static const struct otafleet_rollback_journal_ops ops = {
	.read = fake_read,
	.erase = fake_erase,
	.write = fake_write,
};

static void init_flash(struct fake_flash *flash)
{
	memset(flash, 0, sizeof(*flash));
	memset(flash->slots, 0xff, sizeof(flash->slots));
	flash->fail_erase_slot = -1;
	flash->fail_write_slot = -1;
	flash->fail_read_slot = -1;
	flash->cut_after = -1;
}

static uint32_t crc32_bytes(const void *data, size_t length)
{
	const uint8_t *bytes = data;
	uint32_t crc = UINT32_C(0xffffffff);

	for (size_t index = 0U; index < length; ++index) {
		crc ^= bytes[index];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static void make_legacy_v4_record(struct legacy_rollback_record_v4 *record, uint8_t primary_seed,
				  uint8_t recovery_seed)
{
	memset(record, 0, sizeof(*record));
	record->magic = OTAFLEET_ROLLBACK_MAGIC;
	record->schema = LEGACY_ROLLBACK_SCHEMA;
	record->size = (uint16_t)sizeof(*record);
	record->sequence = 41U;
	record->mode = OTAFLEET_ROLLBACK_MODE_MONITORING;
	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		record->primary_fingerprint[index] = (uint8_t)(primary_seed + index);
		record->recovery_fingerprint[index] = (uint8_t)(recovery_seed + index);
	}
	record->crc32 = 0U;
	record->crc32 = crc32_bytes(record, sizeof(*record));
}

static void test_legacy_v4_requires_explicit_factory_migration(void)
{
	struct fake_flash flash;
	struct legacy_rollback_record_v4 legacy;
	struct otafleet_rollback_record loaded;
	struct otafleet_rollback_record fresh;
	uint8_t before[SLOT_SIZE];

	init_flash(&flash);
	make_legacy_v4_record(&legacy, 0x70U, 0x20U);
	memcpy(flash.slots[0], &legacy, sizeof(legacy));
	memcpy(before, flash.slots[0], sizeof(before));
	memset(&loaded, 0xa5, sizeof(loaded));

	/* A schema-4 MONITORING record can name a candidate that MCUboot has
	 * already reverted. Schema 5 has no authenticated vault identity in that
	 * record, so it must neither load those roles nor silently treat the media
	 * as blank and synthesize new trust.
	 */
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == -EPROTONOSUPPORT);
	for (size_t index = 0U; index < sizeof(loaded); ++index) {
		assert(((const uint8_t *)&loaded)[index] == 0xa5U);
	}
	assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == -EPROTONOSUPPORT);

	otafleet_rollback_record_reset(&fresh);
	assert(otafleet_rollback_journal_save(&ops, &flash, &fresh) == -EPROTONOSUPPORT);
	assert(memcmp(before, flash.slots[0], sizeof(before)) == 0);
}

static void test_valid_v5_anchor_can_replace_one_legacy_copy(void)
{
	struct fake_flash flash;
	struct legacy_rollback_record_v4 legacy;
	struct otafleet_rollback_record trusted;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	make_legacy_v4_record(&legacy, 0x70U, 0x20U);
	memcpy(flash.slots[0], &legacy, sizeof(legacy));
	otafleet_rollback_record_reset(&trusted);
	memcpy(flash.slots[1], &trusted, sizeof(trusted));

	/* A valid schema-5 copy is already the trust anchor. Redundancy repair may
	 * replace the legacy copy, but must never import either legacy identity.
	 */
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(memcmp(&loaded, &trusted, sizeof(loaded)) == 0);
	assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == 0);
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.mode == OTAFLEET_ROLLBACK_MODE_DISARMED);
}

static void test_empty_and_round_trip(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record record;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == -ENODATA);
	otafleet_rollback_record_reset(&record);
	assert(otafleet_rollback_journal_save(&ops, &flash, &record) == 0);
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(memcmp(&record, &loaded, sizeof(record)) == 0);
}

static void test_torn_write_preserves_previous_copy(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record second;
	struct otafleet_rollback_record loaded;

	/* Simulate power loss at every byte boundary, including a completed
	 * write whose acknowledgement was lost. Either intact generation is safe. */
	for (size_t cut = 0U; cut <= sizeof(second); ++cut) {
		init_flash(&flash);
		otafleet_rollback_record_reset(&first);
		assert(otafleet_rollback_journal_save(&ops, &flash, &first) == 0);
		second = first;
		second.sequence++;
		otafleet_rollback_record_seal(&second);
		flash.fail_write_slot = 1;
		flash.partial_write = cut;
		assert(otafleet_rollback_journal_save(&ops, &flash, &second) == -EIO);
		flash.fail_write_slot = -1;
		assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
		assert(memcmp(&loaded, &first, sizeof(loaded)) == 0 ||
		       memcmp(&loaded, &second, sizeof(loaded)) == 0);
	}
}

static void test_power_loss_after_inactive_erase_preserves_active_copy(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record second;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&first);
	assert(otafleet_rollback_journal_save(&ops, &flash, &first) == 0);
	second = first;
	second.sequence++;
	otafleet_rollback_record_seal(&second);
	flash.fail_write_slot = 1;
	flash.partial_write = 0U;
	assert(otafleet_rollback_journal_save(&ops, &flash, &second) == -EIO);
	flash.fail_write_slot = -1;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.sequence == first.sequence);
}

static void test_corrupt_newest_falls_back_to_older(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record second;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&first);
	assert(otafleet_rollback_journal_save(&ops, &flash, &first) == 0);
	second = first;
	second.sequence++;
	otafleet_rollback_record_seal(&second);
	assert(otafleet_rollback_journal_save(&ops, &flash, &second) == 0);
	flash.slots[1][sizeof(second) - 1U] ^= 0x5aU;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.sequence == first.sequence);
}

static void test_stale_write_and_io_errors_are_rejected(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&first);
	assert(otafleet_rollback_journal_save(&ops, &flash, &first) == 0);
	assert(otafleet_rollback_journal_save(&ops, &flash, &first) == -EALREADY);
	flash.fail_read_slot = 0;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == -EIO);
}

static void test_sequence_wrap_is_saved_and_loaded(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record before_wrap;
	struct otafleet_rollback_record after_wrap;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&before_wrap);
	before_wrap.sequence = UINT32_MAX;
	otafleet_rollback_record_seal(&before_wrap);
	assert(otafleet_rollback_journal_save(&ops, &flash, &before_wrap) == 0);
	after_wrap = before_wrap;
	after_wrap.sequence = 0U;
	otafleet_rollback_record_seal(&after_wrap);
	assert(otafleet_rollback_journal_save(&ops, &flash, &after_wrap) == 0);
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.sequence == 0U);
}

static void test_failed_inactive_erase_preserves_active_copy(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record second;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&first);
	assert(otafleet_rollback_journal_save(&ops, &flash, &first) == 0);
	second = first;
	second.sequence++;
	otafleet_rollback_record_seal(&second);
	flash.fail_erase_slot = 1;
	assert(otafleet_rollback_journal_save(&ops, &flash, &second) == -EIO);
	flash.fail_erase_slot = -1;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.sequence == first.sequence);
}

static void test_redundancy_repair_never_synthesizes_trust(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record trusted;
	struct otafleet_rollback_record loaded;
	struct otafleet_rollback_record repaired_first;
	struct otafleet_rollback_record repaired_second;

	init_flash(&flash);
	assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == -ENODATA);
	otafleet_rollback_record_reset(&trusted);
	memcpy(flash.slots[0], &trusted, sizeof(trusted));
	assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == 0);
	memcpy(&repaired_first, flash.slots[0], sizeof(repaired_first));
	memcpy(&repaired_second, flash.slots[1], sizeof(repaired_second));
	assert(otafleet_rollback_record_is_valid(&repaired_first));
	assert(otafleet_rollback_record_is_valid(&repaired_second));

	/* The repaired record is newer. Corrupt it and prove the original trusted
	 * copy remains a valid fallback.
	 */
	flash.slots[1][sizeof(trusted) - 1U] ^= 0x5aU;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(loaded.sequence == trusted.sequence);
}

static void test_equal_sequence_conflict_requires_service(void)
{
	static const uint8_t primary_a[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {1};
	static const uint8_t primary_b[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {2};
	static const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {3};
	static const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {4};
	struct fake_flash flash;
	struct otafleet_rollback_record first;
	struct otafleet_rollback_record second;
	struct otafleet_rollback_record seed;
	struct otafleet_rollback_record loaded;

	init_flash(&flash);
	otafleet_rollback_record_reset(&first);
	otafleet_rollback_record_reset(&second);
	assert(otafleet_rollback_factory_seed(&first, primary_a, recovery, vault));
	assert(otafleet_rollback_factory_seed(&second, primary_b, recovery, vault));
	assert(first.sequence == second.sequence);
	memcpy(flash.slots[0], &first, sizeof(first));
	memcpy(flash.slots[1], &second, sizeof(second));
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == -EBADMSG);

	otafleet_rollback_record_reset(&seed);
	seed.sequence = first.sequence;
	otafleet_rollback_record_seal(&seed);
	/* Faults at either erase/write boundary cannot destroy conflict evidence:
	 * the implementation must reject before the first mutation.
	 */
	for (int slot = -1; slot < 2; ++slot) {
		flash.fail_erase_slot = slot;
		flash.fail_write_slot = slot;
		assert(otafleet_rollback_journal_save(&ops, &flash, &seed) == -EBADMSG);
		assert(memcmp(flash.slots[0], &first, sizeof(first)) == 0);
		assert(memcmp(flash.slots[1], &second, sizeof(second)) == 0);
		assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == -EBADMSG);
		assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == -EBADMSG);
	}
}

static void test_save_cut_at_every_operation_and_write_byte(void)
{
	struct fake_flash flash;
	struct otafleet_rollback_record trusted;
	struct otafleet_rollback_record next;
	struct otafleet_rollback_record loaded;

	otafleet_rollback_record_reset(&trusted);
	next = trusted;
	++next.sequence;
	otafleet_rollback_record_seal(&next);
	/* read A, read B, erase inactive, write, read back */
	for (int cut = 1; cut <= 5; ++cut) {
		init_flash(&flash);
		memcpy(flash.slots[0], &trusted, sizeof(trusted));
		flash.cut_after = cut;
		assert(otafleet_rollback_journal_save(&ops, &flash, &next) == -EIO);
		flash.cut_after = -1; /* reboot */
		assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
		assert(memcmp(&loaded, cut >= 4 ? &next : &trusted, sizeof(loaded)) == 0);
	}
	for (size_t bytes = 0; bytes < sizeof(next); ++bytes) {
		init_flash(&flash);
		memcpy(flash.slots[0], &trusted, sizeof(trusted));
		flash.fail_write_slot = 1;
		flash.partial_write = bytes;
		assert(otafleet_rollback_journal_save(&ops, &flash, &next) == -EIO);
		assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
		assert(memcmp(&loaded, &trusted, sizeof(loaded)) == 0);
	}
}

static void test_factory_epoch_consumes_both_copies(void)
{
	static const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {1};
	static const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {2};
	static const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {5};
	struct fake_flash flash;
	struct otafleet_rollback_record factory;
	struct otafleet_rollback_record loaded;
	bool pending = false;

	init_flash(&flash);
	otafleet_rollback_record_reset(&factory);
	assert(otafleet_rollback_factory_seed(&factory, primary, recovery, vault));
	memcpy(flash.slots[0], &factory, sizeof(factory));
	memcpy(flash.slots[1], &factory, sizeof(factory));
	assert(otafleet_rollback_journal_factory_epoch_pending(&ops, &flash, primary, recovery,
							       vault, &pending) == 0);
	assert(pending);
	assert(otafleet_rollback_journal_consume_factory_epoch(&ops, &flash, primary, recovery,
							       vault) == 0);
	assert(otafleet_rollback_journal_factory_epoch_pending(&ops, &flash, primary, recovery,
							       vault, &pending) == 0);
	assert(!pending);

	/* Corrupt the newest copy: fallback must be another consumed record, never
	 * the original one-shot factory marker.
	 */
	flash.slots[0][sizeof(factory) - 1U] ^= 0x5aU;
	assert(otafleet_rollback_journal_load(&ops, &flash, &loaded) == 0);
	assert(!otafleet_rollback_factory_epoch_is_pending(&loaded, primary, recovery, vault));
}

static void test_factory_epoch_resumes_after_second_copy_power_cut(void)
{
	static const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {3};
	static const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {4};
	static const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE] = {5};
	struct fake_flash flash;
	struct otafleet_rollback_record factory;
	bool pending = false;

	init_flash(&flash);
	otafleet_rollback_record_reset(&factory);
	assert(otafleet_rollback_factory_seed(&factory, primary, recovery, vault));
	memcpy(flash.slots[0], &factory, sizeof(factory));
	memcpy(flash.slots[1], &factory, sizeof(factory));

	/* The first write consumes one copy; fail the write that would consume the
	 * remaining copy, equivalent to power loss at that boundary.
	 */
	flash.fail_write_slot = 0;
	flash.partial_write = 0U;
	assert(otafleet_rollback_journal_consume_factory_epoch(&ops, &flash, primary, recovery,
							       vault) == -EIO);
	flash.fail_write_slot = -1;
	assert(otafleet_rollback_journal_factory_epoch_pending(&ops, &flash, primary, recovery,
							       vault, &pending) == 0);
	assert(!pending);
	assert(otafleet_rollback_journal_repair_redundancy(&ops, &flash) == 0);

	/* Both copies now contain a consumed marker. Losing either copy must not
	 * recreate the factory epoch.
	 */
	flash.slots[1][sizeof(factory) - 1U] ^= 0x5aU;
	assert(otafleet_rollback_journal_factory_epoch_pending(&ops, &flash, primary, recovery,
							       vault, &pending) == 0);
	assert(!pending);
}

int main(void)
{
	test_legacy_v4_requires_explicit_factory_migration();
	test_valid_v5_anchor_can_replace_one_legacy_copy();
	test_empty_and_round_trip();
	test_torn_write_preserves_previous_copy();
	test_power_loss_after_inactive_erase_preserves_active_copy();
	test_corrupt_newest_falls_back_to_older();
	test_stale_write_and_io_errors_are_rejected();
	test_sequence_wrap_is_saved_and_loaded();
	test_failed_inactive_erase_preserves_active_copy();
	test_redundancy_repair_never_synthesizes_trust();
	test_equal_sequence_conflict_requires_service();
	test_save_cut_at_every_operation_and_write_byte();
	test_factory_epoch_consumes_both_copies();
	test_factory_epoch_resumes_after_second_copy_power_cut();
	return 0;
}
