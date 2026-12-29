/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <boot/ota_boot_policy.h>

enum otafleet_ota_verified_image_action
otafleet_ota_verified_image_action(bool secondary_image_matches_target)
{
	return secondary_image_matches_target ? OTAFLEET_OTA_VERIFIED_IMAGE_STAGE_TEST_BOOT
					      : OTAFLEET_OTA_VERIFIED_IMAGE_RECORD_FAILED;
}

enum otafleet_ota_test_boot_action
otafleet_ota_test_boot_action(bool image_is_confirmed, bool transaction_is_pending,
			      bool running_image_matches_target, bool runtime_is_healthy,
			      bool network_is_healthy, bool control_plane_is_authenticated)
{
	if (image_is_confirmed) {
		if (!transaction_is_pending) {
			return OTAFLEET_OTA_TEST_BOOT_NONE;
		}
		return running_image_matches_target ? OTAFLEET_OTA_TEST_BOOT_RECORD_COMMITTED
						    : OTAFLEET_OTA_TEST_BOOT_RECORD_REJECTED;
	}
	if (!transaction_is_pending || !running_image_matches_target || !runtime_is_healthy) {
		return OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT;
	}
	if (!network_is_healthy || !control_plane_is_authenticated) {
		return OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES;
	}
	return OTAFLEET_OTA_TEST_BOOT_CONFIRM;
}
