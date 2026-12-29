/* SPDX-License-Identifier: Apache-2.0 */
/* SPI Backend: ST7796S / ST7735S through mipi-dbi SPI2 (app.overlay). See disp_backend.h. */
#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>
#include "disp_backend.h"
#include "face.h"

#define PANEL DT_CHOSEN(zephyr_display)
#define SMALL_PANEL DT_NODE_HAS_COMPAT(PANEL, sitronix_st7735r)
#if DT_NODE_HAS_COMPAT(PANEL, sitronix_st7796s) || SMALL_PANEL

#if !defined(CONFIG_NETWORKING)
BUILD_ASSERT(DT_PROP(PANEL, width) == WIDTH && DT_PROP(PANEL, height) == HEIGHT,
             "diagnostic clips require 480x320");
#endif

static const struct device *const lcd = DEVICE_DT_GET(PANEL);
static const struct pwm_dt_spec light = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));

static int probe(void)
{
	struct display_capabilities caps;

	if (!device_is_ready(lcd) || !pwm_is_ready_dt(&light)) {
		return -ENODEV;
	}
	display_get_capabilities(lcd, &caps);
	if (caps.x_resolution != DT_PROP(PANEL, width) || caps.y_resolution != DT_PROP(PANEL, height) ||
	    caps.current_pixel_format != PIXEL_FORMAT_RGB_565X) {
		return -EINVAL;
	}
	return 0;
}

static int backlight(int percent)
{
	percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
	return pwm_set_dt(&light, light.period, (uint32_t)((uint64_t)light.period * percent / 100U));
}

static int on(int backlight_percent)
{
	int err = display_blanking_off(lcd);

	if (err && err != -ENOSYS) {
		return err;
	}
	return backlight(backlight_percent);
}

static const struct disp_backend spi = {
	.name = SMALL_PANEL ? "SPI ST7735S" : "SPI ST7796S",
	.width = DT_PROP(PANEL, width),
	.height = DT_PROP(PANEL, height),
	.probe = probe,
	.on = on,
	.backlight = backlight,
};

const struct disp_backend *disp_backend(void)
{
	return &spi;
}

#endif
