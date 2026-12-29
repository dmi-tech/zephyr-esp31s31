/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_status_led.h>

#include <errno.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(otafleet_status_led, LOG_LEVEL_INF);

static atomic_t current_state = ATOMIC_INIT(OTAFLEET_STATUS_LED_BOOT);

static const char *const state_names[] = {
	[OTAFLEET_STATUS_LED_BOOT] = "boot",
	[OTAFLEET_STATUS_LED_PROVISIONING] = "provisioning",
	[OTAFLEET_STATUS_LED_NETWORK_WAIT] = "network-wait",
	[OTAFLEET_STATUS_LED_READY] = "ready",
	[OTAFLEET_STATUS_LED_OTA_DOWNLOADING] = "ota-downloading",
	[OTAFLEET_STATUS_LED_OTA_VERIFYING] = "ota-verifying",
	[OTAFLEET_STATUS_LED_OTA_SUCCESS] = "ota-success",
	[OTAFLEET_STATUS_LED_ERROR] = "error",
	[OTAFLEET_STATUS_LED_ROLLBACK] = "rollback",
};

const char *otafleet_status_led_name(void)
{
	atomic_val_t state = atomic_get(&current_state);

	return state >= 0 && state < ARRAY_SIZE(state_names) ? state_names[state] : "unknown";
}

#if IS_ENABLED(CONFIG_OTAFLEET_STATUS_RGB)

#define STATUS_RED_NODE   DT_ALIAS(otafleet_status_red)
#define STATUS_GREEN_NODE DT_ALIAS(otafleet_status_green)
#define STATUS_BLUE_NODE  DT_ALIAS(otafleet_status_blue)

BUILD_ASSERT(DT_NODE_HAS_STATUS(STATUS_RED_NODE, okay),
	     "otafleet-status-red must reference an enabled GPIO LED");
BUILD_ASSERT(DT_NODE_HAS_STATUS(STATUS_GREEN_NODE, okay),
	     "otafleet-status-green must reference an enabled GPIO LED");
BUILD_ASSERT(DT_NODE_HAS_STATUS(STATUS_BLUE_NODE, okay),
	     "otafleet-status-blue must reference an enabled GPIO LED");

static const struct gpio_dt_spec red = GPIO_DT_SPEC_GET(STATUS_RED_NODE, gpios);
static const struct gpio_dt_spec green = GPIO_DT_SPEC_GET(STATUS_GREEN_NODE, gpios);
static const struct gpio_dt_spec blue = GPIO_DT_SPEC_GET(STATUS_BLUE_NODE, gpios);
static struct k_work_delayable pattern_work;
static atomic_t pattern_step;
static atomic_t initialized;

static void set_rgb(bool red_on, bool green_on, bool blue_on)
{
	(void)gpio_pin_set_dt(&red, red_on ? 1 : 0);
	(void)gpio_pin_set_dt(&green, green_on ? 1 : 0);
	(void)gpio_pin_set_dt(&blue, blue_on ? 1 : 0);
}

static void pattern_update(struct k_work *work)
{
	enum otafleet_status_led_state state =
		(enum otafleet_status_led_state)atomic_get(&current_state);
	unsigned int step = (unsigned int)atomic_inc(&pattern_step);
	k_timeout_t next = K_FOREVER;
	bool on = (step & 1U) == 0U;

	ARG_UNUSED(work);
	switch (state) {
	case OTAFLEET_STATUS_LED_BOOT:
		set_rgb(false, false, true);
		break;
	case OTAFLEET_STATUS_LED_PROVISIONING:
		set_rgb(false, false, on);
		next = on ? K_MSEC(150) : K_MSEC(1850);
		break;
	case OTAFLEET_STATUS_LED_NETWORK_WAIT:
		set_rgb(false, false, on);
		next = on ? K_MSEC(250) : K_MSEC(750);
		break;
	case OTAFLEET_STATUS_LED_READY:
	case OTAFLEET_STATUS_LED_OTA_SUCCESS:
		set_rgb(false, true, false);
		break;
	case OTAFLEET_STATUS_LED_OTA_DOWNLOADING:
		set_rgb(on, on, false);
		next = K_MSEC(250);
		break;
	case OTAFLEET_STATUS_LED_OTA_VERIFYING:
		set_rgb(true, true, false);
		break;
	case OTAFLEET_STATUS_LED_ERROR:
		set_rgb(on, false, false);
		next = K_MSEC(250);
		break;
	case OTAFLEET_STATUS_LED_ROLLBACK:
		set_rgb(on, false, on);
		next = K_MSEC(250);
		break;
	default:
		set_rgb(false, false, false);
		break;
	}
	if (!K_TIMEOUT_EQ(next, K_FOREVER)) {
		(void)k_work_reschedule(&pattern_work, next);
	}
}

int otafleet_status_led_init(void)
{
	const struct gpio_dt_spec *const leds[] = {&red, &green, &blue};

	for (size_t index = 0U; index < ARRAY_SIZE(leds); ++index) {
		if (!gpio_is_ready_dt(leds[index])) {
			return -ENODEV;
		}
		if (gpio_pin_configure_dt(leds[index], GPIO_OUTPUT_INACTIVE) != 0) {
			return -EIO;
		}
	}
	k_work_init_delayable(&pattern_work, pattern_update);
	atomic_set(&initialized, 1);
	otafleet_status_led_set(OTAFLEET_STATUS_LED_BOOT);
	return 0;
}

void otafleet_status_led_set(enum otafleet_status_led_state state)
{
	if (state < OTAFLEET_STATUS_LED_BOOT || state > OTAFLEET_STATUS_LED_ROLLBACK) {
		state = OTAFLEET_STATUS_LED_ERROR;
	}
	atomic_set(&current_state, state);
	atomic_set(&pattern_step, 0);
	if (atomic_get(&initialized) != 0) {
		(void)k_work_reschedule(&pattern_work, K_NO_WAIT);
	}
}

#else

int otafleet_status_led_init(void)
{
	return 0;
}

void otafleet_status_led_set(enum otafleet_status_led_state state)
{
	if (state >= OTAFLEET_STATUS_LED_BOOT && state <= OTAFLEET_STATUS_LED_ROLLBACK) {
		atomic_set(&current_state, state);
	}
}

#endif
