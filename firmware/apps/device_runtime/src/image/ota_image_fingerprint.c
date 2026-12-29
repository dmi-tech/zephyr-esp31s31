/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <image/ota_image_fingerprint.h>

#include <errno.h>

#define MCUBOOT_IMAGE_HEADER_SIZE        32U
#define MCUBOOT_IMAGE_MAGIC              UINT32_C(0x96f3b83d)
#define MCUBOOT_IMAGE_MAGIC_V1           UINT32_C(0x96f3b83c)
#define MCUBOOT_TLV_INFO_SIZE            4U
#define MCUBOOT_TLV_ENTRY_SIZE           4U
#define MCUBOOT_TLV_INFO_MAGIC           UINT16_C(0x6907)
#define MCUBOOT_TLV_PROTECTED_INFO_MAGIC UINT16_C(0x6908)
#define MCUBOOT_TLV_SHA256               UINT16_C(0x0010)
#define MCUBOOT_SHA256_SIZE              32U

static uint16_t get_le16(const uint8_t *input)
{
	return (uint16_t)input[0] | ((uint16_t)input[1] << 8U);
}

static uint32_t get_le32(const uint8_t *input)
{
	return (uint32_t)input[0] | ((uint32_t)input[1] << 8U) | ((uint32_t)input[2] << 16U) |
	       ((uint32_t)input[3] << 24U);
}

static bool range_fits(size_t offset, size_t length, size_t capacity)
{
	return offset <= capacity && length <= capacity - offset;
}

int otafleet_image_fingerprint_extract(otafleet_image_read_fn read_image, void *context,
				       size_t area_size, size_t image_start,
				       uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t header[MCUBOOT_IMAGE_HEADER_SIZE];
	uint8_t info[MCUBOOT_TLV_INFO_SIZE];
	uint8_t entry[MCUBOOT_TLV_ENTRY_SIZE];
	uint32_t magic;
	size_t header_size;
	size_t image_size;
	size_t protected_size;
	size_t tlv_offset;
	size_t regular_offset;
	size_t regular_end;
	uint16_t total;
	bool fingerprint_found = false;
	int result;

	if (read_image == NULL || fingerprint == NULL) {
		return -EINVAL;
	}
	if (!range_fits(image_start, sizeof(header), area_size)) {
		return -EFBIG;
	}
	result = read_image(context, image_start, header, sizeof(header));
	if (result != 0) {
		return result;
	}
	magic = get_le32(&header[0]);
	if (magic != MCUBOOT_IMAGE_MAGIC && magic != MCUBOOT_IMAGE_MAGIC_V1) {
		return -EBADMSG;
	}
	header_size = get_le16(&header[8]);
	protected_size = get_le16(&header[10]);
	image_size = get_le32(&header[12]);
	if (header_size < sizeof(header)) {
		return -EBADMSG;
	}
	if (!range_fits(image_start, header_size, area_size) ||
	    !range_fits(image_start + header_size, image_size, area_size)) {
		return -EFBIG;
	}
	tlv_offset = image_start + header_size + image_size;
	if (!range_fits(tlv_offset, sizeof(info), area_size)) {
		return -EFBIG;
	}
	result = read_image(context, tlv_offset, info, sizeof(info));
	if (result != 0) {
		return result;
	}
	regular_offset = tlv_offset;
	if (get_le16(&info[0]) == MCUBOOT_TLV_PROTECTED_INFO_MAGIC) {
		total = get_le16(&info[2]);
		if (total != protected_size || total < sizeof(info) ||
		    !range_fits(tlv_offset, total, area_size)) {
			return -EBADMSG;
		}
		regular_offset += total;
		if (!range_fits(regular_offset, sizeof(info), area_size)) {
			return -EFBIG;
		}
		result = read_image(context, regular_offset, info, sizeof(info));
		if (result != 0) {
			return result;
		}
	} else if (protected_size != 0U) {
		return -EBADMSG;
	}
	if (get_le16(&info[0]) != MCUBOOT_TLV_INFO_MAGIC) {
		return -EBADMSG;
	}
	total = get_le16(&info[2]);
	if (total < sizeof(info) || !range_fits(regular_offset, total, area_size)) {
		return -EBADMSG;
	}
	regular_end = regular_offset + total;
	regular_offset += sizeof(info);
	while (regular_offset < regular_end) {
		uint16_t type;
		uint16_t length;

		if (!range_fits(regular_offset, sizeof(entry), regular_end)) {
			return -EBADMSG;
		}
		result = read_image(context, regular_offset, entry, sizeof(entry));
		if (result != 0) {
			return result;
		}
		type = get_le16(&entry[0]);
		length = get_le16(&entry[2]);
		regular_offset += sizeof(entry);
		if (!range_fits(regular_offset, length, regular_end)) {
			return -EBADMSG;
		}
		if (type == MCUBOOT_TLV_SHA256) {
			if (length != MCUBOOT_SHA256_SIZE || fingerprint_found) {
				return -EBADMSG;
			}
			result = read_image(context, regular_offset, fingerprint,
					    OTAFLEET_ROLLBACK_FINGERPRINT_SIZE);
			if (result != 0) {
				return result;
			}
			fingerprint_found = true;
		}
		regular_offset += length;
	}
	return fingerprint_found ? 0 : -ENODATA;
}
