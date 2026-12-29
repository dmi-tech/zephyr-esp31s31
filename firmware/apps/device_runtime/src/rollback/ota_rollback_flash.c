/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <rollback/ota_rollback_flash.h>
#include <rollback/ota_rollback_journal.h>

#include <errno.h>
#include <stddef.h>

#include <zephyr/storage/flash_map.h>

static const uint8_t journal_area_ids[2] = {
	PARTITION_ID(boot_health_a_partition),
	PARTITION_ID(boot_health_b_partition),
};

static int journal_area_open(unsigned int slot, const struct flash_area **area)
{
	if (slot >= 2U) {
		return -EINVAL;
	}
	return flash_area_open(journal_area_ids[slot], area);
}

static int journal_read(void *context, unsigned int slot, size_t offset, void *data, size_t length)
{
	const struct flash_area *area;
	int result;

	(void)context;
	result = journal_area_open(slot, &area);
	if (result != 0) {
		return result;
	}
	if (offset > area->fa_size || length > area->fa_size - offset) {
		result = -EFBIG;
	} else {
		result = flash_area_read(area, (off_t)offset, data, length);
	}
	flash_area_close(area);
	return result;
}

static int journal_erase(void *context, unsigned int slot)
{
	const struct flash_area *area;
	int result;

	(void)context;
	result = journal_area_open(slot, &area);
	if (result != 0) {
		return result;
	}
	result = flash_area_flatten(area, 0, area->fa_size);
	flash_area_close(area);
	return result;
}

static int journal_write(void *context, unsigned int slot, size_t offset, const void *data,
			 size_t length)
{
	const struct flash_area *area;
	int result;

	(void)context;
	result = journal_area_open(slot, &area);
	if (result != 0) {
		return result;
	}
	if (offset > area->fa_size || length > area->fa_size - offset ||
	    offset % flash_area_align(area) != 0U || length % flash_area_align(area) != 0U) {
		result = -EINVAL;
	} else {
		result = flash_area_write(area, (off_t)offset, data, length);
	}
	flash_area_close(area);
	return result;
}

static const struct otafleet_rollback_journal_ops flash_ops = {
	.read = journal_read,
	.erase = journal_erase,
	.write = journal_write,
};

int otafleet_rollback_flash_load(struct otafleet_rollback_record *record)
{
	return otafleet_rollback_journal_load(&flash_ops, NULL, record);
}

int otafleet_rollback_flash_save(const struct otafleet_rollback_record *record)
{
	return otafleet_rollback_journal_save(&flash_ops, NULL, record);
}

int otafleet_rollback_flash_repair_redundancy(void)
{
	return otafleet_rollback_journal_repair_redundancy(&flash_ops, NULL);
}

int otafleet_rollback_flash_factory_epoch_pending(
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], bool *pending)
{
	return otafleet_rollback_journal_factory_epoch_pending(&flash_ops, NULL, primary, recovery,
							       vault, pending);
}

int otafleet_rollback_flash_consume_factory_epoch(
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	return otafleet_rollback_journal_consume_factory_epoch(&flash_ops, NULL, primary, recovery,
							       vault);
}
