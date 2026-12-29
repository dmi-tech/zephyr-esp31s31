/*
 * Board-owned OTA status integration.
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_STATUS_LED_H_
#define OTAFLEET_ESP32S3_OTA_STATUS_LED_H_

#ifdef __cplusplus
extern "C" {
#endif

enum otafleet_status_led_state {
	OTAFLEET_STATUS_LED_BOOT = 0,
	OTAFLEET_STATUS_LED_PROVISIONING,
	OTAFLEET_STATUS_LED_NETWORK_WAIT,
	OTAFLEET_STATUS_LED_READY,
	OTAFLEET_STATUS_LED_OTA_DOWNLOADING,
	OTAFLEET_STATUS_LED_OTA_VERIFYING,
	OTAFLEET_STATUS_LED_OTA_SUCCESS,
	OTAFLEET_STATUS_LED_ERROR,
	OTAFLEET_STATUS_LED_ROLLBACK,
};

int otafleet_status_led_init(void);
void otafleet_status_led_set(enum otafleet_status_led_state state);
const char *otafleet_status_led_name(void);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_STATUS_LED_H_ */
