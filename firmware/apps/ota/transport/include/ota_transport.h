/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_TRANSPORT_H_
#define OTAFLEET_ESP32S3_OTA_TRANSPORT_H_

#include <stddef.h>
#include <stdint.h>

#include <ota_contract.h>
#include <ota_durable_state.h>
#include <ota_provisioning.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_ota_poll_command(const struct otafleet_ota_provisioning *provisioning,
			      const char *after_cursor, char *response, size_t response_size,
			      size_t *response_length);

int otafleet_ota_poll_command_with_deadline(const struct otafleet_ota_provisioning *provisioning,
					    const char *after_cursor, char *response,
					    size_t response_size, size_t *response_length,
					    int64_t monotonic_deadline_ms);

int otafleet_ota_report_event(const struct otafleet_ota_provisioning *provisioning,
			      struct otafleet_ota_durable_state *state, const char *code);

/* Reconciles an exact acknowledged event after a local durable checkpoint loss. */
int otafleet_ota_reconcile_event(const struct otafleet_ota_provisioning *provisioning,
				 struct otafleet_ota_durable_state *state, const char *code);

int otafleet_ota_download_artifact(const struct otafleet_ota_provisioning *provisioning,
				   const struct otafleet_ota_artifact *artifact);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_TRANSPORT_H_ */
