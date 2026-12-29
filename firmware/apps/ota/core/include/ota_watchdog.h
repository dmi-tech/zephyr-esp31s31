/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_WATCHDOG_H_
#define OTAFLEET_ESP32S3_OTA_WATCHDOG_H_

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_ota_watchdog_start(void);
int otafleet_ota_watchdog_feed(void);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_WATCHDOG_H_ */
