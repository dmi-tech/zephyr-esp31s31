/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_watchdog_policy.h>

#include <errno.h>
#include <stddef.h>

int otafleet_ota_watchdog_handoff(const struct otafleet_ota_watchdog_ops *ops, void *context,
				  uint32_t timeout_ms, int *channel)
{
	int prefeed_result;
	int installed_channel;
	int result;

	if (ops == NULL || channel == NULL || timeout_ms == 0U || ops->is_ready == NULL ||
	    ops->install_timeout == NULL || ops->setup == NULL || ops->feed == NULL) {
		return -EINVAL;
	}
	*channel = -1;
	if (!ops->is_ready(context)) {
		return -ENODEV;
	}

	/* MCUboot may already have an active channel. Refresh it before the
	 * application performs driver reconfiguration or other initialization.
	 */
	prefeed_result = ops->feed(context, 0);
	installed_channel = ops->install_timeout(context, timeout_ms);
	if (installed_channel == -ENOMEM && prefeed_result == 0) {
		*channel = 0;
		return 0;
	}
	if (installed_channel < 0) {
		return installed_channel;
	}

	result = ops->setup(context);
	if (result != 0) {
		return result;
	}
	result = ops->feed(context, installed_channel);
	if (result != 0) {
		return result;
	}
	*channel = installed_channel;
	return 0;
}
