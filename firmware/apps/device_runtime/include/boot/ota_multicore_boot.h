/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_MULTICORE_BOOT_H_
#define OTAFLEET_ESP32S3_OTA_MULTICORE_BOOT_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTAFLEET_MULTICORE_VERSION_MAX    32U
#define OTAFLEET_MULTICORE_SHA256_HEX_LEN 64U

enum otafleet_boot_slot {
	OTAFLEET_BOOT_SLOT_NONE = 0,
	OTAFLEET_BOOT_SLOT_A,
	OTAFLEET_BOOT_SLOT_B,
};

enum otafleet_multicore_core {
	OTAFLEET_MULTICORE_A55 = 0,
	OTAFLEET_MULTICORE_M33,
	OTAFLEET_MULTICORE_CORE_COUNT,
};

enum otafleet_multicore_phase {
	OTAFLEET_MULTICORE_IDLE = 0,
	OTAFLEET_MULTICORE_STAGED,
	OTAFLEET_MULTICORE_TESTING,
	OTAFLEET_MULTICORE_COMMIT_READY,
	OTAFLEET_MULTICORE_ROLLBACK_REQUIRED,
};

enum otafleet_multicore_decision {
	OTAFLEET_MULTICORE_DECISION_WAIT = 0,
	OTAFLEET_MULTICORE_DECISION_COMMIT,
	OTAFLEET_MULTICORE_DECISION_ROLLBACK,
};

/*
 * Persistent boot-control record shared by a platform-specific slot writer
 * and boot selector. The state machine never changes active_slot until both
 * cores have reported the exact staged version and bundle digest.
 */
struct otafleet_multicore_boot_state {
	uint32_t schema;
	enum otafleet_multicore_phase phase;
	enum otafleet_boot_slot active_slot;
	enum otafleet_boot_slot candidate_slot;
	uint8_t boot_attempts;
	uint8_t max_boot_attempts;
	bool core_verified[OTAFLEET_MULTICORE_CORE_COUNT];
	char version[OTAFLEET_MULTICORE_VERSION_MAX];
	char bundle_sha256[OTAFLEET_MULTICORE_SHA256_HEX_LEN + 1U];
};

void otafleet_multicore_boot_init(struct otafleet_multicore_boot_state *state,
				  enum otafleet_boot_slot active_slot);
int otafleet_multicore_boot_stage(struct otafleet_multicore_boot_state *state, const char *version,
				  const char *bundle_sha256, uint8_t max_boot_attempts);
int otafleet_multicore_boot_begin_test(struct otafleet_multicore_boot_state *state);
enum otafleet_multicore_decision
otafleet_multicore_boot_report(struct otafleet_multicore_boot_state *state,
			       enum otafleet_multicore_core core, const char *version,
			       const char *bundle_sha256, bool healthy);
int otafleet_multicore_boot_commit(struct otafleet_multicore_boot_state *state);
int otafleet_multicore_boot_rollback(struct otafleet_multicore_boot_state *state);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_MULTICORE_BOOT_H_ */
