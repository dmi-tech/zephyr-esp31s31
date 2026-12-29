/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_TEST_BOOT_DEADLINE_H_
#define OTAFLEET_ESP32S3_OTA_TEST_BOOT_DEADLINE_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_ota_test_boot_deadline {
	int64_t expires_at_ms;
	bool armed;
};

void otafleet_ota_test_boot_deadline_start(struct otafleet_ota_test_boot_deadline *deadline,
					   int64_t monotonic_now_ms, int64_t timeout_ms);

bool otafleet_ota_test_boot_deadline_expired(const struct otafleet_ota_test_boot_deadline *deadline,
					     int64_t monotonic_now_ms);
int64_t
otafleet_ota_test_boot_deadline_remaining_ms(const struct otafleet_ota_test_boot_deadline *deadline,
					     int64_t monotonic_now_ms);
int64_t otafleet_ota_test_boot_deadline_clamp_wait_ms(
	const struct otafleet_ota_test_boot_deadline *deadline, int64_t monotonic_now_ms,
	int64_t requested_wait_ms);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_TEST_BOOT_DEADLINE_H_ */
