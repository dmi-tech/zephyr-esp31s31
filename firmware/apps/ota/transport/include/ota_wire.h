/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_WIRE_H_
#define OTAFLEET_ESP32S3_OTA_WIRE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ota_contract.h>

#define OTAFLEET_OTA_WIRE_CURSOR_MAX 1025U

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_ota_command_page {
	bool has_command;
	bool route_digest_valid;
	char cursor[OTAFLEET_OTA_WIRE_CURSOR_MAX];
	struct otafleet_ota_request request;
	uint8_t signature[64];
	size_t signature_length;
	const uint8_t *signed_manifest;
	size_t signed_manifest_length;
};

struct otafleet_ota_event_reconciliation {
	uint32_t sequence;
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char event_id[OTAFLEET_OTA_ID_MAX];
	char request_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char type[OTAFLEET_OTA_TOKEN_MAX];
	char status[OTAFLEET_OTA_TOKEN_MAX];
	char last_code[OTAFLEET_OTA_TOKEN_MAX];
	char event_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
};

/* json is mutable and owns signed_manifest until validation completes. */
int otafleet_ota_parse_command_page(char *json, size_t json_length, const char *trusted_key_name,
				    uint64_t trusted_key_version,
				    struct otafleet_ota_command_page *page);

/* Parses the fixed, minimal mTLS reconciliation response. */
int otafleet_ota_parse_event_reconciliation(
	char *json, size_t json_length, struct otafleet_ota_event_reconciliation *reconciliation);

bool otafleet_ota_verify_ed25519_signature(const uint8_t *manifest, size_t manifest_length,
					   const uint8_t *signature, size_t signature_length,
					   void *key_id_context);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_WIRE_H_ */
