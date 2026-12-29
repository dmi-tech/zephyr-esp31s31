/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <stdbool.h>

#include <profile/profile_health_policy.h>

int main(void)
{
	struct otafleet_profile_health_summary summary = {
		.required_probes = 3U,
		.healthy_probes = 3U,
	};

	assert(otafleet_profile_health_summary_is_healthy(&summary));

	summary.healthy_probes = 2U;
	assert(!otafleet_profile_health_summary_is_healthy(&summary));
	summary.healthy_probes = 3U;

	/* An injected product application must explicitly provide a vote. */
	summary.application_vote_required = true;
	assert(!otafleet_profile_health_summary_is_healthy(&summary));
	summary.application_vote_available = true;
	assert(!otafleet_profile_health_summary_is_healthy(&summary));
	summary.application_vote_healthy = true;
	assert(otafleet_profile_health_summary_is_healthy(&summary));

	/* A supplied vote is authoritative even when it was optional. */
	summary.application_vote_required = false;
	summary.application_vote_healthy = false;
	assert(!otafleet_profile_health_summary_is_healthy(&summary));

	return 0;
}
