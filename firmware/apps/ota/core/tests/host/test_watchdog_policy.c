/* SPDX-License-Identifier: Apache-2.0 */

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include <ota_watchdog_policy.h>

struct fake_watchdog {
	bool ready;
	int prefeed_result;
	int install_result;
	int setup_result;
	int running_feed_result;
	int install_calls;
	int setup_calls;
	int feed_calls;
	uint32_t installed_timeout_ms;
};

static bool fake_ready(void *context)
{
	return ((struct fake_watchdog *)context)->ready;
}

static int fake_install(void *context, uint32_t timeout_ms)
{
	struct fake_watchdog *fake = context;

	fake->install_calls++;
	fake->installed_timeout_ms = timeout_ms;
	return fake->install_result;
}

static int fake_setup(void *context)
{
	struct fake_watchdog *fake = context;

	fake->setup_calls++;
	return fake->setup_result;
}

static int fake_feed(void *context, int channel)
{
	struct fake_watchdog *fake = context;

	fake->feed_calls++;
	if (fake->feed_calls == 1 && channel == 0) {
		return fake->prefeed_result;
	}
	return fake->running_feed_result;
}

static const struct otafleet_ota_watchdog_ops fake_ops = {
	.is_ready = fake_ready,
	.install_timeout = fake_install,
	.setup = fake_setup,
	.feed = fake_feed,
};

static void test_active_bootloader_with_fresh_app_driver_reconfigures(void)
{
	struct fake_watchdog fake = {
		.ready = true,
		/* Hardware is active from MCUboot, while this application's driver
		 * state was reconstructed from fresh BSS.
		 */
		.prefeed_result = 0,
		.install_result = 3,
		.setup_result = 0,
		.running_feed_result = 0,
	};
	int channel = -1;

	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == 0);
	assert(channel == 3);
	assert(fake.install_calls == 1);
	assert(fake.setup_calls == 1);
	assert(fake.feed_calls == 2);
	assert(fake.installed_timeout_ms == 25000U);
}

static void test_active_bootloader_watchdog_is_adopted(void)
{
	struct fake_watchdog fake = {
		.ready = true,
		.prefeed_result = 0,
		.install_result = -ENOMEM,
		.running_feed_result = 0,
	};
	int channel = -1;

	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == 0);
	assert(channel == 0);
	assert(fake.install_calls == 1);
	assert(fake.setup_calls == 0);
	assert(fake.feed_calls == 1);
}

static void test_invalid_handoff_fails_closed(void)
{
	struct fake_watchdog fake = {
		.ready = false,
	};
	int channel = -1;

	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == -ENODEV);
	assert(channel == -1);
	assert(fake.install_calls == 0);
	assert(fake.feed_calls == 0);
}

static void test_unproven_existing_watchdog_is_rejected(void)
{
	struct fake_watchdog fake = {
		.ready = true,
		.prefeed_result = -EIO,
		.install_result = -ENOMEM,
	};
	int channel = -1;

	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == -ENOMEM);
	assert(channel == -1);
}

static void test_driver_failures_do_not_publish_a_channel(void)
{
	struct fake_watchdog fake = {
		.ready = true,
		.install_result = 2,
		.setup_result = -EIO,
	};
	int channel = 42;

	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == -EIO);
	assert(channel == -1);
	assert(fake.feed_calls == 1);

	fake.setup_result = 0;
	fake.feed_calls = 0;
	fake.running_feed_result = -EACCES;
	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, &channel) == -EACCES);
	assert(channel == -1);
	assert(fake.feed_calls == 2);
}

static void test_invalid_arguments_never_touch_hardware(void)
{
	struct fake_watchdog fake = {.ready = true};
	struct otafleet_ota_watchdog_ops missing = fake_ops;
	int channel = -1;

	assert(otafleet_ota_watchdog_handoff(NULL, &fake, 25000U, &channel) == -EINVAL);
	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 0, &channel) == -EINVAL);
	assert(otafleet_ota_watchdog_handoff(&fake_ops, &fake, 25000U, NULL) == -EINVAL);
	missing.feed = NULL;
	assert(otafleet_ota_watchdog_handoff(&missing, &fake, 25000U, &channel) == -EINVAL);
	assert(fake.feed_calls == 0);
	assert(fake.install_calls == 0);
	assert(fake.setup_calls == 0);
}

int main(void)
{
	test_active_bootloader_with_fresh_app_driver_reconfigures();
	test_active_bootloader_watchdog_is_adopted();
	test_invalid_handoff_fails_closed();
	test_unproven_existing_watchdog_is_rejected();
	test_driver_failures_do_not_publish_a_channel();
	test_invalid_arguments_never_touch_hardware();
	return 0;
}
