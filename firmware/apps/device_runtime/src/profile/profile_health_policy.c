/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <profile/profile_health_policy.h>

bool otafleet_profile_health_summary_is_healthy(
	const struct otafleet_profile_health_summary *summary)
{
	if (summary == NULL || summary->healthy_probes != summary->required_probes) {
		return false;
	}
	if (summary->application_vote_required && !summary->application_vote_available) {
		return false;
	}
	return !summary->application_vote_available || summary->application_vote_healthy;
}
