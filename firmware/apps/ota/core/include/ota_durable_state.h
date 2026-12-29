/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_DURABLE_STATE_H_
#define OTAFLEET_ESP32S3_OTA_DURABLE_STATE_H_

#include <stdbool.h>
#include <stdint.h>

#include <ota_contract.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef OTAFLEET_OTA_STATE_SCHEMA
#define OTAFLEET_OTA_STATE_SCHEMA 6U
#endif

/*
 * Persistent PSA ITS identifier shared by the runtime and the physical
 * factory provisioner.  Keeping it in the durable-state contract prevents a
 * provisioner from declaring success without creating the state the runtime
 * needs before it can bring up networking.
 */
#define OTAFLEET_OTA_STATE_UID UINT64_C(0x0e0a0002)

enum otafleet_ota_phase {
	OTAFLEET_OTA_PHASE_IDLE = 0,
	OTAFLEET_OTA_PHASE_ACCEPTED,
	OTAFLEET_OTA_PHASE_DOWNLOADING,
	OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED,
	OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING,
	OTAFLEET_OTA_PHASE_COMMITTED_PENDING_REPORT,
	OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT,
};

struct otafleet_ota_durable_state {
	uint32_t schema;
	uint32_t crc32;
	uint32_t phase;
	uint32_t downloaded_size;
	uint32_t next_event_sequence;
	char cursor[OTAFLEET_OTA_CURSOR_MAX];
	char last_transaction_id[OTAFLEET_OTA_ID_MAX];
	char last_idempotency_key[OTAFLEET_OTA_ID_MAX];
	char transaction_started_at[40];
	char event_head_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	/* Persisted before an event PUT so a lost HTTP acknowledgement can be
	 * retried with byte-identical evidence instead of creating a 409 conflict.
	 */
	char pending_event_occurred_at[40];
	uint32_t pending_event_sequence;
	char installed_version[OTAFLEET_OTA_VERSION_MAX];
	bool confirmed_route_valid;
	struct otafleet_ota_route_snapshot confirmed_route;
	char confirmed_route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_request active_request;
	uint8_t active_signature[64];
	uint32_t active_signature_len;
	int64_t candidate_armed_at_ms;
	int64_t candidate_failed_at_ms;
};

void otafleet_ota_state_reset(struct otafleet_ota_durable_state *state);
void otafleet_ota_state_reset_transaction_preserve_replay(struct otafleet_ota_durable_state *state);
void otafleet_ota_state_seal(struct otafleet_ota_durable_state *state);
bool otafleet_ota_state_is_valid(const struct otafleet_ota_durable_state *state);
bool otafleet_ota_state_reconcile_running_version(struct otafleet_ota_durable_state *state,
						  const char *running_version);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_DURABLE_STATE_H_ */
