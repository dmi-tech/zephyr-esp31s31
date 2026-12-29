/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_FLASH_H_
#define OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_FLASH_H_

#include <stddef.h>
#include <stdint.h>

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_image_fingerprint_flash(uint8_t flash_area_id, size_t image_start,
				     uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);

/* Locate a retained image by an existing journal role, never by header alone.
 * Only offset zero and (for offset swap) the first sector boundary are legal.
 * This matches the bounded SHA-256 TLV; callers must retain signature checks
 * before executing recovery. It must not choose a download/write destination.
 */
int otafleet_image_fingerprint_flash_resolve(
	uint8_t flash_area_id, const uint8_t expected[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	size_t *image_start);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_FLASH_H_ */
