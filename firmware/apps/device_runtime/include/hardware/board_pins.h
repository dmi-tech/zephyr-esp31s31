/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <zephyr/devicetree.h>
#include <zephyr/dt-bindings/pinctrl/esp32s31-pinctrl.h>

/* DMIS31 has two 32-bit GPIO banks. Resolve the active controller, including
 * pinctrl states replaced by a display, audio or camera overlay. */
#define DMIS31_BANK_WIDTH 32U
#define DMIS31_GPIO(node, prop) \
	(DT_GPIO_PIN(node, prop) + DMIS31_BANK_WIDTH * \
	 DT_SAME_NODE(DT_GPIO_CTLR(node, prop), DT_NODELABEL(gpio1)))
#define DMIS31_MUX(dev, group, index) \
	DT_PROP_BY_IDX(DT_CHILD(DT_PINCTRL_0(dev, 0), group), pinmux, index)
#define DMIS31_PAD(dev, group, index) \
	((DMIS31_MUX(dev, group, index) >> ESP32_PIN_NUM_SHIFT) & ESP32_PIN_NUM_MASK)

#define DMIS31_I2S_PAD(group, index) DMIS31_PAD(DT_NODELABEL(i2s0), group, index)
#define DMIS31_BACKLIGHT DT_NODELABEL(lcd_backlight)
#define DMIS31_PWM_PAD(node) DMIS31_PAD(DT_PWMS_CTLR(node), group1, DT_PWMS_CHANNEL(node))
