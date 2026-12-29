/*
 * Panel back end through the Zephyr display API: the board's 0.96" ST7735S
 * (160x80, see the board DTS). The panel takes RGB565 high byte first, and
 * one display_write per pixel row keeps the picture straight on it (found
 * with apps/dmis31_llm).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>

#include "lcd.h"

#if !DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a)

static const struct device *const dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct pwm_dt_spec bl = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
static struct display_capabilities caps;
static bool ok;

int lcd_init(void)
{
	if (!device_is_ready(dev)) {
		return -ENODEV;
	}
	display_get_capabilities(dev, &caps);
	display_blanking_off(dev);
	ok = true;
	lcd_backlight(100);
	return 0;
}

bool lcd_ready(void)
{
	return ok;
}

int lcd_width(void)
{
	return caps.x_resolution;
}

int lcd_height(void)
{
	return caps.y_resolution;
}

bool lcd_swap(void)
{
	return true;
}

const char *lcd_name(void)
{
	return dev->name;
}

void lcd_flush(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
	ARG_UNUSED(ctx);
	struct display_buffer_descriptor d = {
		.buf_size = w * 2, .width = w, .height = 1, .pitch = w};

	for (int r = 0; r < h; r++) {
		display_write(dev, x, y + r, &d, &px[r * w]);
	}
}

void lcd_backlight(int percent)
{
	if (pwm_is_ready_dt(&bl)) {
		pwm_set_dt(&bl, PWM_KHZ(1), PWM_KHZ(1) * CLAMP(percent, 0, 100) / 100);
	}
}

#endif /* !DT_HAS_COMPAT_STATUS_OKAY(dmi_nv3041a) */
