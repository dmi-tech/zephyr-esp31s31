/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <bootutil/fault_injection_hardening.h>
#include <bootutil/bootutil.h>
#include <bootutil/image.h>
#include <watchdog.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

#include <image/ota_image_fingerprint_flash.h>
#include <rollback/ota_recovery_vault.h>

#define OTAFLEET_VAULT_IO_CHUNK              256U
#define OTAFLEET_VAULT_MAX_SECONDARY_SECTORS 2048U

/* These MCUboot loader helpers are intentionally used to give standalone
 * vault validation the same initialized slot geometry as normal slot
 * validation. Passing a NULL loader state is invalid for scratch-swap builds
 * because bootutil_img_validate() derives its size limit from that geometry.
 */
struct boot_sector_buffer;
int boot_open_all_flash_areas(struct boot_loader_state *state);
void boot_close_all_flash_areas(struct boot_loader_state *state);
int boot_read_sectors(struct boot_loader_state *state, struct boot_sector_buffer *sectors);

static bool fingerprints_equal(const uint8_t first[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			       const uint8_t second[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t difference = 0U;

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		difference |= first[index] ^ second[index];
	}
	return difference == 0U;
}

static bool vault_is_physically_protected(void)
{
	/* ESP32-S3 has no verified vault protection backend in this product.
	 * Refuse vault restoration; a DTS read-only flag is insufficient.
	 */
	return false;
}

static int area_view(uint8_t area_id, size_t start, const struct flash_area **opened,
		     struct flash_area *view)
{
	int result = flash_area_open(area_id, opened);

	if (result != 0) {
		return result;
	}
	if (start >= (*opened)->fa_size) {
		flash_area_close(*opened);
		*opened = NULL;
		return -EFBIG;
	}
	*view = **opened;
	view->fa_off += start;
	view->fa_size -= start;
	return 0;
}

static bool signed_image_is_valid(uint8_t area_id, size_t start)
{
	const struct flash_area *opened = NULL;
	struct boot_loader_state *state = boot_get_loader_state();
	struct flash_area view;
	struct image_header header;
	uint8_t temporary[OTAFLEET_VAULT_IO_CHUNK];
	FIH_DECLARE(validation, FIH_FAILURE);
	int result;

	boot_state_init(state);
	result = boot_open_all_flash_areas(state);
	if (result != 0) {
		return false;
	}
	result = boot_read_sectors(state, NULL);
	if (result != 0) {
		boot_close_all_flash_areas(state);
		return false;
	}
	result = area_view(area_id, start, &opened, &view);

	if (result != 0) {
		boot_close_all_flash_areas(state);
		return false;
	}
	result = flash_area_read(&view, 0, &header, sizeof(header));
	if (result == 0 && header.ih_magic == IMAGE_MAGIC && header.ih_hdr_size >= sizeof(header)) {
		MCUBOOT_WATCHDOG_FEED();
		FIH_CALL(bootutil_img_validate, validation, state, &header, &view, temporary,
			 sizeof(temporary), NULL, 0, NULL);
		MCUBOOT_WATCHDOG_FEED();
	}
	flash_area_close(opened);
	boot_close_all_flash_areas(state);
	return result == 0 && FIH_EQ(validation, FIH_SUCCESS);
}

static int signed_image_length(const struct flash_area *area, size_t start, size_t *length)
{
	struct image_header header;
	struct image_tlv_info tlv;
	size_t tlv_offset;
	size_t total;
	int result;

	if (start > area->fa_size || sizeof(header) > area->fa_size - start) {
		return -EFBIG;
	}
	result = flash_area_read(area, start, &header, sizeof(header));
	if (result != 0 || header.ih_magic != IMAGE_MAGIC || header.ih_hdr_size < sizeof(header)) {
		return result != 0 ? result : -EBADMSG;
	}
	tlv_offset = (size_t)header.ih_hdr_size + header.ih_img_size + header.ih_protect_tlv_size;
	if (tlv_offset > area->fa_size - start ||
	    sizeof(tlv) > area->fa_size - start - tlv_offset) {
		return -EFBIG;
	}
	result = flash_area_read(area, start + tlv_offset, &tlv, sizeof(tlv));
	if (result != 0 ||
	    (tlv.it_magic != IMAGE_TLV_INFO_MAGIC && tlv.it_magic != IMAGE_TLV_PROT_INFO_MAGIC) ||
	    tlv.it_tlv_tot < sizeof(tlv)) {
		return result != 0 ? result : -EBADMSG;
	}
	total = tlv_offset + tlv.it_tlv_tot;
	if (total > area->fa_size - start) {
		return -EFBIG;
	}
	*length = total;
	return 0;
}

static int erase_secondary_bounded(const struct flash_area *secondary)
{
	struct flash_pages_info page;
	size_t erase_offset = 0U;
	unsigned int sector_count = 0U;
	int result;

	while (erase_offset < secondary->fa_size) {
		if (sector_count >= OTAFLEET_VAULT_MAX_SECONDARY_SECTORS) {
			return -EFBIG;
		}
		result = flash_get_page_info_by_offs(
			secondary->fa_dev, secondary->fa_off + (off_t)erase_offset, &page);
		if (result != 0) {
			return result;
		}
		/* Require exact forward progress inside this partition. A corrupt or
		 * unsupported page-layout implementation must fail closed instead of
		 * trapping MCUboot in an unbounded erase loop.
		 */
		if (page.start_offset != secondary->fa_off + (off_t)erase_offset ||
		    page.size == 0U || page.size > secondary->fa_size - erase_offset) {
			return -EIO;
		}
		MCUBOOT_WATCHDOG_FEED();
		result = flash_area_erase(secondary, (off_t)erase_offset, page.size);
		MCUBOOT_WATCHDOG_FEED();
		if (result != 0) {
			return result;
		}
		erase_offset += page.size;
		++sector_count;
	}
	return 0;
}

int otafleet_recovery_vault_inspect(const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
				    struct otafleet_recovery_vault_status *status)
{
	int result;

	if (expected == NULL || primary == NULL || status == NULL) {
		return -EINVAL;
	}
	memset(status, 0, sizeof(*status));
	result = otafleet_image_fingerprint_flash(PARTITION_ID(recovery_partition), 0U,
						  status->fingerprint);
	if (result != 0) {
		return result;
	}
	status->present = true;
	status->matches_record = fingerprints_equal(status->fingerprint, expected);
	status->differs_from_primary = !fingerprints_equal(status->fingerprint, primary);
	status->signature_valid = signed_image_is_valid(PARTITION_ID(recovery_partition), 0U);
	status->physically_protected = vault_is_physically_protected();
	return 0;
}

int otafleet_recovery_vault_restore_secondary(
	size_t secondary_start, const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	const struct flash_area *vault = NULL;
	const struct flash_area *secondary = NULL;
	uint8_t buffer[OTAFLEET_VAULT_IO_CHUNK];
	uint8_t restored[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	size_t image_length;
	size_t chunk_count;
	size_t chunk;
	int result;

	if (expected == NULL || !vault_is_physically_protected() ||
	    !signed_image_is_valid(PARTITION_ID(recovery_partition), 0U)) {
		return -EACCES;
	}
	result = flash_area_open(PARTITION_ID(recovery_partition), &vault);
	if (result == 0) {
		result = flash_area_open(PARTITION_ID(slot1_partition), &secondary);
	}
	if (result != 0) {
		if (vault != NULL) {
			flash_area_close(vault);
		}
		return result;
	}
	result = signed_image_length(vault, 0U, &image_length);
	if (result == 0 && (secondary_start > secondary->fa_size ||
			    image_length > secondary->fa_size - secondary_start)) {
		result = -EFBIG;
	}
	if (result == 0) {
		result = erase_secondary_bounded(secondary);
	}
	chunk_count = result == 0 ? image_length / sizeof(buffer) +
					    (image_length % sizeof(buffer) != 0U ? 1U : 0U)
				  : 0U;
	for (chunk = 0U; result == 0 && chunk < chunk_count; ++chunk) {
		size_t offset = chunk * sizeof(buffer);
		size_t length = image_length - offset;

		if (length > sizeof(buffer)) {
			length = sizeof(buffer);
		}
		MCUBOOT_WATCHDOG_FEED();
		result = flash_area_read(vault, (off_t)offset, buffer, length);
		if (result == 0) {
			result = flash_area_write(secondary, (off_t)(secondary_start + offset),
						  buffer, length);
		}
		MCUBOOT_WATCHDOG_FEED();
	}
	flash_area_close(secondary);
	flash_area_close(vault);
	if (result != 0) {
		return result;
	}
	MCUBOOT_WATCHDOG_FEED();
	result = otafleet_image_fingerprint_flash(PARTITION_ID(slot1_partition), secondary_start,
						  restored);
	if (result != 0 || !fingerprints_equal(restored, expected) ||
	    !signed_image_is_valid(PARTITION_ID(slot1_partition), secondary_start)) {
		return result != 0 ? result : -EBADMSG;
	}
	MCUBOOT_WATCHDOG_FEED();
	return 0;
}

bool otafleet_recovery_secondary_signature_valid(size_t secondary_start)
{
	return signed_image_is_valid(PARTITION_ID(slot1_partition), secondary_start);
}
