/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_IMAGE_IDENTITY_H_
#define OTAFLEET_ESP32S3_OTA_IMAGE_IDENTITY_H_

#include <stdbool.h>

#include <ota_durable_state.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_ota_running_image_matches(const struct otafleet_ota_durable_state *state,
				       bool *matches);

int otafleet_ota_downloaded_image_matches(const struct otafleet_ota_durable_state *state,
					  bool *matches);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_IMAGE_IDENTITY_H_ */
