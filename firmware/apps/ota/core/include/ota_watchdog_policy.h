/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_WATCHDOG_POLICY_H_
#define OTAFLEET_ESP32S3_OTA_WATCHDOG_POLICY_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_ota_watchdog_ops {
	bool (*is_ready)(void *context);
	int (*install_timeout)(void *context, uint32_t timeout_ms);
	int (*setup)(void *context);
	int (*feed)(void *context, int channel);
};

int otafleet_ota_watchdog_handoff(const struct otafleet_ota_watchdog_ops *ops, void *context,
				  uint32_t timeout_ms, int *channel);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_WATCHDOG_POLICY_H_ */
