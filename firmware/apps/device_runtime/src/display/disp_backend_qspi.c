/* SPDX-License-Identifier: Apache-2.0 */
/*
 * QSPI Backend: the NV3041A 480x272 panel (display_nv3041a.c, qspi43.overlay).
 * See disp_backend.h. Builds; not run yet (no panel).
 *
 * The clips are 480x320: face.c centres the picture, so the 272 rows shown are
 * rows 24..295 of each clip (the face; the top and bottom margins are cut).
 */
#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pwm.h>
#include "disp_backend.h"
#include "face.h"

#define PANEL DT_CHOSEN(zephyr_display)
#if DT_NODE_HAS_COMPAT(PANEL, dmi_nv3041a)

BUILD_ASSERT(DT_PROP(PANEL, width) == WIDTH && DT_PROP(PANEL, height) <= HEIGHT,
	     "480 wide, at most 320 high: the clips are cropped, never scaled");

static const struct device *const lcd = DEVICE_DT_GET(PANEL);
static const struct pwm_dt_spec light = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));

static int probe(void)
{
	struct display_capabilities caps;

	if (!device_is_ready(lcd) || !pwm_is_ready_dt(&light)) {
		return -ENODEV;
	}
	display_get_capabilities(lcd, &caps);
	if (caps.x_resolution != WIDTH || caps.y_resolution > HEIGHT ||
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

	return err ? err : backlight(backlight_percent);
}

static const struct disp_backend qspi = {
	.name = "QSPI NV3041A",
	.width = DT_PROP(PANEL, width),
	.height = DT_PROP(PANEL, height),
	.probe = probe,
	.on = on,
	.backlight = backlight,
};

const struct disp_backend *disp_backend(void)
{
	return &qspi;
}

#endif
