/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <image/ota_image_fingerprint.h>

#define IMAGE_SIZE 512U

static void put_le16(uint8_t *output, uint16_t value)
{
	output[0] = (uint8_t)value;
	output[1] = (uint8_t)(value >> 8U);
}

static void put_le32(uint8_t *output, uint32_t value)
{
	output[0] = (uint8_t)value;
	output[1] = (uint8_t)(value >> 8U);
	output[2] = (uint8_t)(value >> 16U);
	output[3] = (uint8_t)(value >> 24U);
}

static int memory_read(void *context, size_t offset, void *data, size_t length)
{
	uint8_t *image = context;

	if (offset > IMAGE_SIZE || length > IMAGE_SIZE - offset) {
		return -EIO;
	}
	memcpy(data, &image[offset], length);
	return 0;
}

static void create_image(uint8_t image[IMAGE_SIZE], size_t start, bool protected_tlv)
{
	size_t tlv = start + 32U + 64U;
	size_t regular = tlv;

	memset(image, 0xff, IMAGE_SIZE);
	put_le32(&image[start], UINT32_C(0x96f3b83d));
	put_le16(&image[start + 8U], 32U);
	put_le16(&image[start + 10U], protected_tlv ? 8U : 0U);
	put_le32(&image[start + 12U], 64U);
	if (protected_tlv) {
		put_le16(&image[tlv], UINT16_C(0x6908));
		put_le16(&image[tlv + 2U], 8U);
		put_le16(&image[tlv + 4U], UINT16_C(0x0050));
		put_le16(&image[tlv + 6U], 0U);
		regular += 8U;
	}
	put_le16(&image[regular], UINT16_C(0x6907));
	put_le16(&image[regular + 2U], 40U);
	put_le16(&image[regular + 4U], UINT16_C(0x0010));
	put_le16(&image[regular + 6U], 32U);
	for (size_t index = 0U; index < 32U; ++index) {
		image[regular + 8U + index] = (uint8_t)(0xa0U + index);
	}
}

static void test_valid_images_and_offset(void)
{
	uint8_t image[IMAGE_SIZE];
	uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	assert(sizeof(fingerprint) == 32U);

	create_image(image, 0U, false);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == 0);
	for (size_t index = 0U; index < sizeof(fingerprint); ++index) {
		assert(fingerprint[index] == (uint8_t)(0xa0U + index));
	}
	create_image(image, 128U, true);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 128U,
						  fingerprint) == 0);
}

static void test_malformed_images_fail_closed(void)
{
	uint8_t image[IMAGE_SIZE];
	uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];

	create_image(image, 0U, false);
	image[0] ^= 0x80U;
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EBADMSG);

	create_image(image, 0U, false);
	put_le16(&image[8], 16U);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EBADMSG);

	create_image(image, 0U, false);
	put_le32(&image[12], UINT32_MAX);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EFBIG);

	create_image(image, 0U, true);
	put_le16(&image[32U + 64U + 2U], 12U);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EBADMSG);

	create_image(image, 0U, false);
	put_le16(&image[32U + 64U + 4U], UINT16_C(0x0024));
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -ENODATA);

	create_image(image, 0U, false);
	put_le16(&image[32U + 64U + 6U], UINT16_MAX);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EBADMSG);

	create_image(image, 0U, false);
	put_le16(&image[32U + 64U + 2U], 76U);
	put_le16(&image[32U + 64U + 40U], UINT16_C(0x0010));
	put_le16(&image[32U + 64U + 42U], 32U);
	memcpy(&image[32U + 64U + 44U], &image[32U + 64U + 8U], 32U);
	assert(otafleet_image_fingerprint_extract(memory_read, image, sizeof(image), 0U,
						  fingerprint) == -EBADMSG);
}

int main(void)
{
	test_valid_images_and_offset();
	test_malformed_images_fail_closed();
	return 0;
}
