/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_watchdog.h>
#include <ota_watchdog_policy.h>

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/watchdog.h>

#define OTAFLEET_WATCHDOG_NODE DT_ALIAS(watchdog0)

static const struct device *const watchdog = DEVICE_DT_GET(OTAFLEET_WATCHDOG_NODE);
static int watchdog_channel = -1;

/* The policy callback context owns only this synchronous, borrowed pointer.
 * Zephyr device APIs retain the const qualification of DEVICE_DT_GET().
 */
struct watchdog_context {
	const struct device *device;
};

static const struct device *watchdog_device(void *context)
{
	const struct watchdog_context *guard = context;

	return guard->device;
}

static bool watchdog_is_ready(void *context)
{
	return device_is_ready(watchdog_device(context));
}

static int watchdog_install_timeout(void *context, uint32_t timeout_ms)
{
	const struct wdt_timeout_cfg timeout = {
		.window =
			{
				.min = 0U,
				.max = timeout_ms,
			},
		.callback = NULL,
		.flags = WDT_FLAG_RESET_SOC,
	};

	return wdt_install_timeout(watchdog_device(context), &timeout);
}

static int watchdog_setup(void *context)
{
	return wdt_setup(watchdog_device(context), 0U);
}

static int watchdog_feed(void *context, int channel)
{
	return wdt_feed(watchdog_device(context), channel);
}

static const struct otafleet_ota_watchdog_ops watchdog_ops = {
	.is_ready = watchdog_is_ready,
	.install_timeout = watchdog_install_timeout,
	.setup = watchdog_setup,
	.feed = watchdog_feed,
};

int otafleet_ota_watchdog_start(void)
{
	if (watchdog_channel >= 0) {
		return wdt_feed(watchdog, watchdog_channel);
	}
	struct watchdog_context context = {
		.device = watchdog,
	};

	return otafleet_ota_watchdog_handoff(&watchdog_ops, &context,
					     CONFIG_OTAFLEET_OTA_WATCHDOG_TIMEOUT_MS,
					     &watchdog_channel);
}

int otafleet_ota_watchdog_feed(void)
{
	return watchdog_channel >= 0 ? wdt_feed(watchdog, watchdog_channel) : -EACCES;
}
