/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_PROFILE_HEALTH_POLICY_H_
#define OTAFLEET_ESP32S3_PROFILE_HEALTH_POLICY_H_

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct otafleet_profile_health_summary {
	size_t required_probes;
	size_t healthy_probes;
	bool application_vote_required;
	bool application_vote_available;
	bool application_vote_healthy;
};

bool otafleet_profile_health_summary_is_healthy(
	const struct otafleet_profile_health_summary *summary);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_PROFILE_HEALTH_POLICY_H_ */
