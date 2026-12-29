/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <image/ota_image_identity.h>
#include <ota_watchdog.h>

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <psa/crypto.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>

#define IMAGE_HASH_CHUNK_SIZE 512U

static int hex_nibble(char value)
{
	if (value >= '0' && value <= '9') {
		return value - '0';
	}
	if (value >= 'a' && value <= 'f') {
		return value - 'a' + 10;
	}
	return -EINVAL;
}

static int digest_matches_hex(const uint8_t *digest, size_t digest_length, const char *expected,
			      bool *matches)
{
	uint8_t difference = 0U;

	for (size_t index = 0U; index < digest_length; ++index) {
		int high = hex_nibble(expected[index * 2U]);
		int low = hex_nibble(expected[index * 2U + 1U]);

		if (high < 0 || low < 0) {
			return -EINVAL;
		}
		difference |= digest[index] ^ (uint8_t)((high << 4) | low);
	}
	if (expected[digest_length * 2U] != '\0') {
		return -EINVAL;
	}
	*matches = difference == 0U;
	return 0;
}

static int image_matches(const struct otafleet_ota_durable_state *state, uint8_t flash_area_id,
			 bool *matches)
{
	psa_hash_operation_t operation = PSA_HASH_OPERATION_INIT;
	const struct flash_area *image = NULL;
	uint8_t buffer[IMAGE_HASH_CHUNK_SIZE];
	uint8_t digest[PSA_HASH_LENGTH(PSA_ALG_SHA_256)];
	size_t digest_length = 0U;
	size_t start_offset = boot_get_image_start_offset(flash_area_id);
	size_t remaining;
	off_t offset = (off_t)start_offset;
	psa_status_t status;
	int result;

	if (state == NULL || matches == NULL || state->active_request.artifact.size == 0U) {
		return -EINVAL;
	}
	*matches = false;
	result = flash_area_open(flash_area_id, &image);
	if (result != 0) {
		return result;
	}
	remaining = state->active_request.artifact.size;
	if (start_offset > image->fa_size || remaining > image->fa_size - start_offset) {
		result = -EFBIG;
		goto out;
	}
	status = psa_hash_setup(&operation, PSA_ALG_SHA_256);
	if (status != PSA_SUCCESS) {
		result = -EIO;
		goto out;
	}
	while (remaining > 0U) {
		size_t chunk = remaining > sizeof(buffer) ? sizeof(buffer) : remaining;

		result = flash_area_read(image, offset, buffer, chunk);
		if (result != 0) {
			goto abort_hash;
		}
		status = psa_hash_update(&operation, buffer, chunk);
		if (status != PSA_SUCCESS) {
			result = -EIO;
			goto abort_hash;
		}
		offset += (off_t)chunk;
		remaining -= chunk;
		(void)otafleet_ota_watchdog_feed();
	}
	status = psa_hash_finish(&operation, digest, sizeof(digest), &digest_length);
	if (status != PSA_SUCCESS || digest_length != sizeof(digest)) {
		result = -EIO;
		goto abort_hash;
	}
	result = digest_matches_hex(digest, digest_length, state->active_request.artifact.sha256,
				    matches);
	goto out;

abort_hash:
	(void)psa_hash_abort(&operation);
out:
	flash_area_close(image);
	return result;
}

int otafleet_ota_running_image_matches(const struct otafleet_ota_durable_state *state,
				       bool *matches)
{
	return image_matches(state, PARTITION_ID(slot0_partition), matches);
}

int otafleet_ota_downloaded_image_matches(const struct otafleet_ota_durable_state *state,
					  bool *matches)
{
	return image_matches(state, PARTITION_ID(slot1_partition), matches);
}
