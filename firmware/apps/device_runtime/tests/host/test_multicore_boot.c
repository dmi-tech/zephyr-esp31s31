/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <boot/ota_multicore_boot.h>

#define VERSION "1.0.1"
#define DIGEST  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

static struct otafleet_multicore_boot_state staged_state(void)
{
	struct otafleet_multicore_boot_state state;

	otafleet_multicore_boot_init(&state, OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_stage(&state, VERSION, DIGEST, 2U) == 0);
	return state;
}

static void test_initial_state_and_staging_use_inactive_slot(void)
{
	struct otafleet_multicore_boot_state state;

	otafleet_multicore_boot_init(&state, OTAFLEET_BOOT_SLOT_A);
	assert(state.phase == OTAFLEET_MULTICORE_IDLE);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
	assert(state.candidate_slot == OTAFLEET_BOOT_SLOT_NONE);

	assert(otafleet_multicore_boot_stage(&state, VERSION, DIGEST, 2U) == 0);
	assert(state.phase == OTAFLEET_MULTICORE_STAGED);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
	assert(state.candidate_slot == OTAFLEET_BOOT_SLOT_B);
	assert(strcmp(state.version, VERSION) == 0);
	assert(strcmp(state.bundle_sha256, DIGEST) == 0);
}

static void test_maximum_length_metadata_copy_is_terminated(void)
{
	struct otafleet_multicore_boot_state state;
	char version[OTAFLEET_MULTICORE_VERSION_MAX];

	memset(version, '1', sizeof(version) - 1U);
	version[1] = '.';
	version[3] = '.';
	version[sizeof(version) - 1U] = '\0';
	otafleet_multicore_boot_init(&state, OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_stage(&state, version, DIGEST, 2U) == 0);
	assert(memcmp(state.version, version, sizeof(state.version)) == 0);
	assert(state.bundle_sha256[OTAFLEET_MULTICORE_SHA256_HEX_LEN] == '\0');
}

static void test_both_cores_must_verify_before_commit(void)
{
	struct otafleet_multicore_boot_state state = staged_state();

	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(state.boot_attempts == 1U);
	assert(otafleet_multicore_boot_report(&state, OTAFLEET_MULTICORE_A55, VERSION, DIGEST,
					      true) == OTAFLEET_MULTICORE_DECISION_WAIT);
	assert(state.phase == OTAFLEET_MULTICORE_TESTING);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_commit(&state) == -EAGAIN);

	assert(otafleet_multicore_boot_report(&state, OTAFLEET_MULTICORE_M33, VERSION, DIGEST,
					      true) == OTAFLEET_MULTICORE_DECISION_COMMIT);
	assert(state.phase == OTAFLEET_MULTICORE_COMMIT_READY);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_commit(&state) == 0);
	assert(state.phase == OTAFLEET_MULTICORE_IDLE);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_B);
	assert(state.candidate_slot == OTAFLEET_BOOT_SLOT_NONE);
}

static void test_version_or_digest_mismatch_rolls_back_both_cores(void)
{
	struct otafleet_multicore_boot_state state = staged_state();

	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_report(&state, OTAFLEET_MULTICORE_A55, "1.0.2", DIGEST,
					      true) == OTAFLEET_MULTICORE_DECISION_ROLLBACK);
	assert(state.phase == OTAFLEET_MULTICORE_ROLLBACK_REQUIRED);
	assert(otafleet_multicore_boot_commit(&state) == -EPERM);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_rollback(&state) == 0);
	assert(state.phase == OTAFLEET_MULTICORE_IDLE);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);

	state = staged_state();
	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_report(
		       &state, OTAFLEET_MULTICORE_M33, VERSION,
		       "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
		       true) == OTAFLEET_MULTICORE_DECISION_ROLLBACK);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
}

static void test_failed_core_or_exhausted_boot_attempts_rolls_back(void)
{
	struct otafleet_multicore_boot_state state = staged_state();

	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_report(&state, OTAFLEET_MULTICORE_M33, VERSION, DIGEST,
					      false) == OTAFLEET_MULTICORE_DECISION_ROLLBACK);

	state = staged_state();
	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_begin_test(&state) == -ETIMEDOUT);
	assert(state.phase == OTAFLEET_MULTICORE_ROLLBACK_REQUIRED);
	assert(state.active_slot == OTAFLEET_BOOT_SLOT_A);
}

static void test_invalid_staging_inputs_fail_closed(void)
{
	struct otafleet_multicore_boot_state state;

	otafleet_multicore_boot_init(&state, OTAFLEET_BOOT_SLOT_A);
	assert(otafleet_multicore_boot_stage(&state, "1.0", DIGEST, 2U) == -EINVAL);
	assert(otafleet_multicore_boot_stage(&state, "01.0.0", DIGEST, 2U) == -EINVAL);
	assert(otafleet_multicore_boot_stage(&state, VERSION, "abcd", 2U) == -EINVAL);
	assert(otafleet_multicore_boot_stage(&state, VERSION, DIGEST, 0U) == -EINVAL);
	assert(state.phase == OTAFLEET_MULTICORE_IDLE);
}

static void test_invalid_core_identifier_fails_closed(void)
{
	struct otafleet_multicore_boot_state state = staged_state();

	assert(otafleet_multicore_boot_begin_test(&state) == 0);
	assert(otafleet_multicore_boot_report(&state, (enum otafleet_multicore_core) - 1, VERSION,
					      DIGEST,
					      true) == OTAFLEET_MULTICORE_DECISION_ROLLBACK);
	assert(state.phase == OTAFLEET_MULTICORE_ROLLBACK_REQUIRED);
}

int main(void)
{
	test_initial_state_and_staging_use_inactive_slot();
	test_maximum_length_metadata_copy_is_terminated();
	test_both_cores_must_verify_before_commit();
	test_version_or_digest_mismatch_rolls_back_both_cores();
	test_failed_core_or_exhausted_boot_attempts_rolls_back();
	test_invalid_staging_inputs_fail_closed();
	test_invalid_core_identifier_fails_closed();
	puts("atomic multicore boot-control tests passed");
	return 0;
}
