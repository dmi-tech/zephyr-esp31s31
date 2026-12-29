/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <boot/ota_multicore_boot.h>

#include <errno.h>
#include <stddef.h>
#include <string.h>

#define OTAFLEET_MULTICORE_BOOT_SCHEMA 1U

static size_t bounded_text_length(const char *text, size_t limit)
{
	size_t length = 0U;

	while (length < limit && text[length] != '\0') {
		++length;
	}
	return length;
}

static bool exact_semver(const char *version)
{
	unsigned int components = 0U;
	unsigned int digits = 0U;
	size_t length = 0U;
	bool leading_zero = false;

	if (version == NULL) {
		return false;
	}
	while (length < OTAFLEET_MULTICORE_VERSION_MAX && version[length] != '\0') {
		char value = version[length++];

		if (value >= '0' && value <= '9') {
			if (digits == 0U) {
				leading_zero = value == '0';
			} else if (leading_zero) {
				return false;
			}
			++digits;
			continue;
		}
		if (value != '.' || digits == 0U || components >= 2U) {
			return false;
		}
		++components;
		digits = 0U;
		leading_zero = false;
	}
	return length > 0U && length < OTAFLEET_MULTICORE_VERSION_MAX && components == 2U &&
	       digits > 0U;
}

static bool exact_sha256(const char *digest)
{
	if (digest == NULL) {
		return false;
	}
	for (size_t i = 0U; i < OTAFLEET_MULTICORE_SHA256_HEX_LEN; ++i) {
		if (!((digest[i] >= '0' && digest[i] <= '9') ||
		      (digest[i] >= 'a' && digest[i] <= 'f'))) {
			return false;
		}
	}
	return digest[OTAFLEET_MULTICORE_SHA256_HEX_LEN] == '\0';
}

static void clear_candidate(struct otafleet_multicore_boot_state *state)
{
	state->candidate_slot = OTAFLEET_BOOT_SLOT_NONE;
	state->boot_attempts = 0U;
	state->max_boot_attempts = 0U;
	state->core_verified[OTAFLEET_MULTICORE_A55] = false;
	state->core_verified[OTAFLEET_MULTICORE_M33] = false;
	state->version[0] = '\0';
	state->bundle_sha256[0] = '\0';
}

void otafleet_multicore_boot_init(struct otafleet_multicore_boot_state *state,
				  enum otafleet_boot_slot active_slot)
{
	if (state == NULL) {
		return;
	}
	memset(state, 0, sizeof(*state));
	state->schema = OTAFLEET_MULTICORE_BOOT_SCHEMA;
	state->phase = OTAFLEET_MULTICORE_IDLE;
	state->active_slot =
		active_slot == OTAFLEET_BOOT_SLOT_B ? OTAFLEET_BOOT_SLOT_B : OTAFLEET_BOOT_SLOT_A;
}

int otafleet_multicore_boot_stage(struct otafleet_multicore_boot_state *state, const char *version,
				  const char *bundle_sha256, uint8_t max_boot_attempts)
{
	size_t version_length;

	if (state == NULL || state->schema != OTAFLEET_MULTICORE_BOOT_SCHEMA ||
	    state->phase != OTAFLEET_MULTICORE_IDLE || !exact_semver(version) ||
	    !exact_sha256(bundle_sha256) || max_boot_attempts == 0U) {
		return -EINVAL;
	}

	clear_candidate(state);
	state->candidate_slot = state->active_slot == OTAFLEET_BOOT_SLOT_A ? OTAFLEET_BOOT_SLOT_B
									   : OTAFLEET_BOOT_SLOT_A;
	state->max_boot_attempts = max_boot_attempts;
	/* Both inputs have an exact, bounded format after the guards above. */
	version_length = bounded_text_length(version, sizeof(state->version) - 1U);
	memcpy(state->version, version, version_length);
	state->version[version_length] = '\0';
	memcpy(state->bundle_sha256, bundle_sha256, OTAFLEET_MULTICORE_SHA256_HEX_LEN);
	state->bundle_sha256[OTAFLEET_MULTICORE_SHA256_HEX_LEN] = '\0';
	state->phase = OTAFLEET_MULTICORE_STAGED;
	return 0;
}

int otafleet_multicore_boot_begin_test(struct otafleet_multicore_boot_state *state)
{
	if (state == NULL || (state->phase != OTAFLEET_MULTICORE_STAGED &&
			      state->phase != OTAFLEET_MULTICORE_TESTING)) {
		return -EINVAL;
	}
	if (state->boot_attempts >= state->max_boot_attempts) {
		state->phase = OTAFLEET_MULTICORE_ROLLBACK_REQUIRED;
		return -ETIMEDOUT;
	}

	++state->boot_attempts;
	state->core_verified[OTAFLEET_MULTICORE_A55] = false;
	state->core_verified[OTAFLEET_MULTICORE_M33] = false;
	state->phase = OTAFLEET_MULTICORE_TESTING;
	return 0;
}

enum otafleet_multicore_decision
otafleet_multicore_boot_report(struct otafleet_multicore_boot_state *state,
			       enum otafleet_multicore_core core, const char *version,
			       const char *bundle_sha256, bool healthy)
{
	if (state == NULL || state->phase != OTAFLEET_MULTICORE_TESTING || (int)core < 0 ||
	    core >= OTAFLEET_MULTICORE_CORE_COUNT || !healthy || version == NULL ||
	    bundle_sha256 == NULL || strcmp(version, state->version) != 0 ||
	    strcmp(bundle_sha256, state->bundle_sha256) != 0) {
		if (state != NULL) {
			state->phase = OTAFLEET_MULTICORE_ROLLBACK_REQUIRED;
		}
		return OTAFLEET_MULTICORE_DECISION_ROLLBACK;
	}

	state->core_verified[core] = true;
	if (!state->core_verified[OTAFLEET_MULTICORE_A55] ||
	    !state->core_verified[OTAFLEET_MULTICORE_M33]) {
		return OTAFLEET_MULTICORE_DECISION_WAIT;
	}
	state->phase = OTAFLEET_MULTICORE_COMMIT_READY;
	return OTAFLEET_MULTICORE_DECISION_COMMIT;
}

int otafleet_multicore_boot_commit(struct otafleet_multicore_boot_state *state)
{
	if (state == NULL || state->phase == OTAFLEET_MULTICORE_ROLLBACK_REQUIRED) {
		return -EPERM;
	}
	if (state->phase != OTAFLEET_MULTICORE_COMMIT_READY) {
		return -EAGAIN;
	}

	state->active_slot = state->candidate_slot;
	clear_candidate(state);
	state->phase = OTAFLEET_MULTICORE_IDLE;
	return 0;
}

int otafleet_multicore_boot_rollback(struct otafleet_multicore_boot_state *state)
{
	if (state == NULL || state->phase != OTAFLEET_MULTICORE_ROLLBACK_REQUIRED) {
		return -EINVAL;
	}
	clear_candidate(state);
	state->phase = OTAFLEET_MULTICORE_IDLE;
	return 0;
}
