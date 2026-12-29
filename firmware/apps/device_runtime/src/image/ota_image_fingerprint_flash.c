/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <image/ota_image_fingerprint.h>
#include <image/ota_image_fingerprint_flash.h>

#include <errno.h>
#include <string.h>

#include <zephyr/storage/flash_map.h>

struct flash_image_reader {
	const struct flash_area *area;
};

static int read_flash_image(void *context, size_t offset, void *data, size_t length)
{
	const struct flash_image_reader *reader = context;

	if (offset > reader->area->fa_size || length > reader->area->fa_size - offset) {
		return -EFBIG;
	}
	return flash_area_read(reader->area, (off_t)offset, data, length);
}

int otafleet_image_fingerprint_flash(uint8_t flash_area_id, size_t image_start,
				     uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	struct flash_image_reader reader;
	int result = flash_area_open(flash_area_id, &reader.area);

	if (result != 0) {
		return result;
	}
	result = otafleet_image_fingerprint_extract(read_flash_image, &reader, reader.area->fa_size,
						    image_start, fingerprint);
	flash_area_close(reader.area);
	return result;
}

int otafleet_image_fingerprint_flash_resolve(
	uint8_t flash_area_id, const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	size_t *image_start)
{
	struct flash_image_reader reader;
	uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t nonzero = 0U;
	size_t offsets[2] = {0U, 0U};
	size_t offset_count = 1U;
	size_t matched = SIZE_MAX;
	int result;

	if (expected == NULL || image_start == NULL) {
		return -EINVAL;
	}
	*image_start = SIZE_MAX;
	for (size_t index = 0U; index < sizeof(fingerprint); ++index) {
		nonzero |= expected[index];
	}
	if (nonzero == 0U) {
		return -EINVAL;
	}
	result = flash_area_open(flash_area_id, &reader.area);
	if (result != 0) {
		return result;
	}
#if defined(CONFIG_BOOT_SWAP_USING_OFFSET) ||                                                      \
	defined(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_USING_OFFSET)
	struct flash_sector sector;
	uint32_t count = 1U;

	result = flash_area_sectors(reader.area, &count, &sector);
	if ((result != 0 && result != -ENOMEM) || count != 1U) {
		result = result != 0 ? result : -EIO;
		goto out;
	}
	if (sector.fs_off != 0U || sector.fs_size == 0U || sector.fs_size >= reader.area->fa_size) {
		result = -EFBIG;
		goto out;
	}
	offsets[offset_count++] = sector.fs_size;
#endif
	for (size_t index = 0U; index < offset_count; ++index) {
		result = otafleet_image_fingerprint_extract(read_flash_image, &reader,
							    reader.area->fa_size, offsets[index],
							    fingerprint);
		if (result == -EBADMSG || result == -ENODATA || result == -EFBIG) {
			continue;
		}
		if (result != 0) {
			goto out;
		}
		if (memcmp(fingerprint, expected, sizeof(fingerprint)) != 0) {
			continue;
		}
		if (matched != SIZE_MAX) {
			result = -EBADMSG;
			goto out;
		}
		matched = offsets[index];
	}
	result = matched == SIZE_MAX ? -ENOENT : 0;
	if (result == 0) {
		*image_start = matched;
	}
out:
	flash_area_close(reader.area);
	return result;
}
