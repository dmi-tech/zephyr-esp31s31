/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_H_
#define OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_H_

#include <stddef.h>
#include <stdint.h>

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*otafleet_image_read_fn)(void *context, size_t offset, void *data, size_t length);

int otafleet_image_fingerprint_extract(otafleet_image_read_fn read_image, void *context,
				       size_t area_size, size_t image_start,
				       uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_IMAGE_FINGERPRINT_H_ */
