/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>

static const struct device *const watchdog = DEVICE_DT_GET(DT_ALIAS(watchdog0));
static int watchdog_channel = -1;

static void watchdog_fail_closed(const char *operation, int result)
{
	printk("OTAFleet MCUboot watchdog %s failed: %d; rebooting\n", operation, result);
	for (;;) {
		sys_reboot(SYS_REBOOT_COLD);
	}
}

void mcuboot_watchdog_setup(void)
{
	const struct wdt_timeout_cfg timeout = {
		.window =
			{
				.min = 0U,
				.max = CONFIG_BOOT_WATCHDOG_TIMEOUT_MS,
			},
		.callback = NULL,
		.flags = WDT_FLAG_RESET_SOC,
	};

	int result;

	/* Recovery-vault inspection runs from an APPLICATION-level SYS_INIT hook,
	 * before MCUboot's main() calls MCUBOOT_WATCHDOG_SETUP().  It deliberately
	 * feeds around long flash reads, so setup must be safe both from that early
	 * path and from main().
	 */
	if (watchdog_channel >= 0) {
		result = wdt_feed(watchdog, watchdog_channel);
		if (result != 0) {
			watchdog_fail_closed("setup-feed", result);
		}
		return;
	}

	if (!device_is_ready(watchdog)) {
		watchdog_fail_closed("device-ready", -1);
	}
	watchdog_channel = wdt_install_timeout(watchdog, &timeout);
	if (watchdog_channel < 0) {
		watchdog_fail_closed("install", watchdog_channel);
	}
	result = wdt_setup(watchdog, 0U);
	if (result != 0) {
		watchdog_fail_closed("setup", result);
	}
	result = wdt_feed(watchdog, watchdog_channel);
	if (result != 0) {
		watchdog_fail_closed("initial-feed", result);
	}
}

void mcuboot_watchdog_feed(void)
{
	int result;

	if (watchdog_channel < 0) {
		mcuboot_watchdog_setup();
	}
	result = wdt_feed(watchdog, watchdog_channel);
	if (result != 0) {
		watchdog_fail_closed("feed", result);
	}
}
