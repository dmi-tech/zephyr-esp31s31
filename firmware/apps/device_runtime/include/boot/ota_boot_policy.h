/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_BOOT_POLICY_H_
#define OTAFLEET_ESP32S3_OTA_BOOT_POLICY_H_

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum otafleet_ota_test_boot_action {
	OTAFLEET_OTA_TEST_BOOT_NONE = 0,
	OTAFLEET_OTA_TEST_BOOT_RECORD_REJECTED,
	OTAFLEET_OTA_TEST_BOOT_RECORD_COMMITTED,
	OTAFLEET_OTA_TEST_BOOT_CONFIRM,
	OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES,
	OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT,
};

enum otafleet_ota_verified_image_action {
	OTAFLEET_OTA_VERIFIED_IMAGE_STAGE_TEST_BOOT = 0,
	OTAFLEET_OTA_VERIFIED_IMAGE_RECORD_FAILED,
};

enum otafleet_ota_test_boot_action
otafleet_ota_test_boot_action(bool image_is_confirmed, bool transaction_is_pending,
			      bool running_image_matches_target, bool runtime_is_healthy,
			      bool network_is_healthy, bool control_plane_is_authenticated);

enum otafleet_ota_verified_image_action
otafleet_ota_verified_image_action(bool secondary_image_matches_target);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_BOOT_POLICY_H_ */
