/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_durable_state.h>

#include <stddef.h>
#include <string.h>

static size_t bounded_length(const char *value, size_t capacity)
{
	size_t length = 0U;

	while (length < capacity && value[length] != '\0') {
		++length;
	}
	return length;
}

static uint32_t state_crc32(const struct otafleet_ota_durable_state *state)
{
	struct otafleet_ota_durable_state copy = *state;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	copy.crc32 = 0U;
	for (size_t i = 0U; i < sizeof(copy); ++i) {
		crc ^= bytes[i];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

void otafleet_ota_state_reset(struct otafleet_ota_durable_state *state)
{
	if (state == NULL) {
		return;
	}
	memset(state, 0, sizeof(*state));
	state->schema = OTAFLEET_OTA_STATE_SCHEMA;
	state->phase = OTAFLEET_OTA_PHASE_IDLE;
	state->next_event_sequence = 1U;
	otafleet_ota_state_seal(state);
}

void otafleet_ota_state_reset_transaction_preserve_replay(struct otafleet_ota_durable_state *state)
{
	struct otafleet_ota_durable_state previous;

	if (!otafleet_ota_state_is_valid(state)) {
		return;
	}
	previous = *state;
	otafleet_ota_state_reset(state);
	memcpy(state->cursor, previous.cursor, sizeof(state->cursor));
	memcpy(state->last_transaction_id, previous.last_transaction_id,
	       sizeof(state->last_transaction_id));
	memcpy(state->last_idempotency_key, previous.last_idempotency_key,
	       sizeof(state->last_idempotency_key));
	state->next_event_sequence = previous.next_event_sequence;
	memcpy(state->event_head_sha256, previous.event_head_sha256,
	       sizeof(state->event_head_sha256));
	otafleet_ota_state_seal(state);
}

void otafleet_ota_state_seal(struct otafleet_ota_durable_state *state)
{
	if (state == NULL) {
		return;
	}
	state->crc32 = 0U;
	state->crc32 = state_crc32(state);
}

bool otafleet_ota_state_is_valid(const struct otafleet_ota_durable_state *state)
{
	if (state == NULL || state->schema != OTAFLEET_OTA_STATE_SCHEMA ||
	    state->phase > OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT ||
	    state->next_event_sequence == 0U ||
	    bounded_length(state->cursor, sizeof(state->cursor)) == sizeof(state->cursor) ||
	    bounded_length(state->last_transaction_id, sizeof(state->last_transaction_id)) ==
		    sizeof(state->last_transaction_id) ||
	    bounded_length(state->last_idempotency_key, sizeof(state->last_idempotency_key)) ==
		    sizeof(state->last_idempotency_key) ||
	    bounded_length(state->transaction_started_at, sizeof(state->transaction_started_at)) ==
		    sizeof(state->transaction_started_at) ||
	    bounded_length(state->event_head_sha256, sizeof(state->event_head_sha256)) ==
		    sizeof(state->event_head_sha256) ||
	    bounded_length(state->pending_event_occurred_at,
			   sizeof(state->pending_event_occurred_at)) ==
		    sizeof(state->pending_event_occurred_at) ||
	    bounded_length(state->installed_version, sizeof(state->installed_version)) ==
		    sizeof(state->installed_version) ||
	    bounded_length(state->confirmed_route_sha256, sizeof(state->confirmed_route_sha256)) ==
		    sizeof(state->confirmed_route_sha256) ||
	    bounded_length(state->active_request.from_version,
			   sizeof(state->active_request.from_version)) ==
		    sizeof(state->active_request.from_version) ||
	    bounded_length(state->active_request.target_version,
			   sizeof(state->active_request.target_version)) ==
		    sizeof(state->active_request.target_version) ||
	    state->active_signature_len > sizeof(state->active_signature) ||
	    state->candidate_armed_at_ms < 0 || state->candidate_failed_at_ms < 0 ||
	    (state->candidate_failed_at_ms != 0 &&
	     (state->candidate_armed_at_ms == 0 ||
	      state->candidate_failed_at_ms < state->candidate_armed_at_ms)) ||
	    ((state->pending_event_sequence == 0U) !=
	     (state->pending_event_occurred_at[0] == '\0')) ||
	    (state->pending_event_sequence != 0U &&
	     state->pending_event_sequence != state->next_event_sequence)) {
		return false;
	}
	return state->crc32 == state_crc32(state);
}

bool otafleet_ota_state_reconcile_running_version(struct otafleet_ota_durable_state *state,
						  const char *running_version)
{
	size_t length;

	if (!otafleet_ota_state_is_valid(state) || running_version == NULL ||
	    state->phase != OTAFLEET_OTA_PHASE_IDLE) {
		return false;
	}
	length = bounded_length(running_version, sizeof(state->installed_version));
	if (length == 0U || length == sizeof(state->installed_version) ||
	    strcmp(state->installed_version, running_version) == 0) {
		return false;
	}
	memcpy(state->installed_version, running_version, length);
	state->installed_version[length] = '\0';
	otafleet_ota_state_seal(state);
	return true;
}
