/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <stdbool.h>

#include <boot/ota_boot_policy.h>

int main(void)
{
	/* Exercise every combination, including simultaneous firmware/network
	 * failures. An external outage must never override a firmware rejection. */
	for (unsigned int mask = 0U; mask < 64U; ++mask) {
		bool confirmed = (mask & 1U) != 0U;
		bool pending = (mask & 2U) != 0U;
		bool matches = (mask & 4U) != 0U;
		bool runtime = (mask & 8U) != 0U;
		bool network = (mask & 16U) != 0U;
		bool authenticated = (mask & 32U) != 0U;
		enum otafleet_ota_test_boot_action action = otafleet_ota_test_boot_action(
			confirmed, pending, matches, runtime, network, authenticated);

		if (confirmed) {
			assert(action ==
			       (!pending ? OTAFLEET_OTA_TEST_BOOT_NONE
					 : (matches ? OTAFLEET_OTA_TEST_BOOT_RECORD_COMMITTED
						    : OTAFLEET_OTA_TEST_BOOT_RECORD_REJECTED)));
		} else if (!pending || !matches || !runtime) {
			assert(action == OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT);
		} else if (!network || !authenticated) {
			assert(action == OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES);
		} else {
			assert(action == OTAFLEET_OTA_TEST_BOOT_CONFIRM);
		}
	}
	assert(otafleet_ota_verified_image_action(true) ==
	       OTAFLEET_OTA_VERIFIED_IMAGE_STAGE_TEST_BOOT);
	assert(otafleet_ota_verified_image_action(false) ==
	       OTAFLEET_OTA_VERIFIED_IMAGE_RECORD_FAILED);
	assert(otafleet_ota_test_boot_action(true, false, false, false, false, false) ==
	       OTAFLEET_OTA_TEST_BOOT_NONE);
	/* Power loss after arming MCUboot but before persisting the transaction
	 * must never turn a same-version/same-digest reinstall into a false
	 * committed event when the confirmed old image starts again.
	 */
	assert(otafleet_ota_test_boot_action(true, false, true, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_NONE);
	assert(otafleet_ota_test_boot_action(true, true, false, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_RECORD_REJECTED);
	assert(otafleet_ota_test_boot_action(true, true, true, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_RECORD_COMMITTED);
	assert(otafleet_ota_test_boot_action(false, true, true, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_CONFIRM);
	assert(otafleet_ota_test_boot_action(false, false, false, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT);
	/* Connectivity is an external dependency, not evidence that the firmware
	 * crashed. Keep the test image pending and restart its soak after the
	 * dependency recovers.
	 */
	assert(otafleet_ota_test_boot_action(false, true, true, true, false, true) ==
	       OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES);
	assert(otafleet_ota_test_boot_action(false, true, true, false, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT);
	assert(otafleet_ota_test_boot_action(false, true, false, true, true, true) ==
	       OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT);
	assert(otafleet_ota_test_boot_action(false, true, true, true, true, false) ==
	       OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES);
	return 0;
}
