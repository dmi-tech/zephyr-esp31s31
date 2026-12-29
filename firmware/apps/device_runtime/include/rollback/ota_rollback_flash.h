/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_ROLLBACK_FLASH_H_
#define OTAFLEET_ESP32S3_OTA_ROLLBACK_FLASH_H_

#include <rollback/ota_crash_rollback.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_rollback_flash_load(struct otafleet_rollback_record *record);
int otafleet_rollback_flash_save(const struct otafleet_rollback_record *record);
int otafleet_rollback_flash_repair_redundancy(void);
int otafleet_rollback_flash_factory_epoch_pending(
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE], bool *pending);
int otafleet_rollback_flash_consume_factory_epoch(
	const uint8_t primary[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t recovery[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
	const uint8_t vault[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_ROLLBACK_FLASH_H_ */
