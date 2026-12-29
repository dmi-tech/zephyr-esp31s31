/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_RECOVERY_H_
#define OTAFLEET_ESP32S3_OTA_RECOVERY_H_

#include <stdbool.h>
#include <stdint.h>

#include <ota_provisioning.h>
#include <ota_recovery_policy.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_ota_recovery_init(const struct otafleet_ota_provisioning *provisioning);
void otafleet_ota_recovery_set_status(uint32_t ota_phase, bool network_healthy);
enum otafleet_recovery_action otafleet_ota_recovery_take_action(void);
int otafleet_ota_recovery_validate_target(void);
int otafleet_ota_recovery_begin_ota(void);
int otafleet_ota_tls_lock(void);
int otafleet_ota_tls_lock_timeout(uint32_t timeout_ms);
void otafleet_ota_tls_unlock(void);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_RECOVERY_H_ */
