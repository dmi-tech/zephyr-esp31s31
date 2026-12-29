/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_ED25519_H_
#define OTAFLEET_ESP32S3_OTA_ED25519_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool otafleet_ed25519_verify_message(const uint8_t *message, size_t message_length,
				     const uint8_t signature[64], const uint8_t public_key[32]);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_ED25519_H_ */
