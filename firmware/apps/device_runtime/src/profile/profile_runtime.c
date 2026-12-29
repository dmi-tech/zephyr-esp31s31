/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <profile/profile_runtime.h>
#include <profile/profile_health_policy.h>

LOG_MODULE_REGISTER(otafleet_profile, LOG_LEVEL_INF);

#if !defined(OTAFLEET_EXTERNAL_APPLICATION)
__weak int otafleet_business_application_start(void)
{
	return 0;
}

__weak bool otafleet_business_application_is_healthy(void)
{
	return true;
}

__weak bool otafleet_business_application_health_vote_available(void)
{
	return false;
}
#endif

bool otafleet_profile_is_healthy(void)
{
	struct otafleet_profile_health_summary summary = {
		.required_probes = 0U,
#if defined(OTAFLEET_EXTERNAL_APPLICATION)
		.application_vote_required = true,
#endif
	};

	summary.application_vote_available = otafleet_business_application_health_vote_available();
	if (summary.application_vote_available) {
		summary.application_vote_healthy = otafleet_business_application_is_healthy();
	}
	return otafleet_profile_health_summary_is_healthy(&summary);
}

int otafleet_profile_start(void)
{
	LOG_INF("Hardware profile: %s", CONFIG_OTAFLEET_HARDWARE_PROFILE_NAME);
	return otafleet_business_application_start();
}
