/* SPDX-License-Identifier: Apache-2.0 */
/* H1 wiring of the coupled display/audio profiles. Reject any duplicated
 * signal before linking. */
#include <zephyr/devicetree.h>
#include <zephyr/dt-bindings/pinctrl/esp32s31-pinctrl.h>
#include <zephyr/sys/util.h>

#include "board_pins.h"

#define SPI(i) DMIS31_PAD(DT_NODELABEL(spi2), group1, i)
#ifndef CONFIG_DMIS31_CAMERA_UART
BUILD_ASSERT(!DT_NODE_HAS_STATUS(DT_NODELABEL(uart2), okay), "UART2 conflicts with H1");
#endif
/* Duplicate case labels are compile errors, even when this function is unused. */
static inline void check_h1_pins(void)
{
    switch (0) {
    case DMIS31_GPIO(DT_PATH(zephyr_user), spk_en_gpios):
    case DMIS31_GPIO(DT_PATH(zephyr_user), talk_gpios):
    case DMIS31_I2S_PAD(group1, 0): case DMIS31_I2S_PAD(group1, 1): case DMIS31_I2S_PAD(group1, 2):
    case DMIS31_I2S_PAD(group2, 0):
    case SPI(0): case SPI(1):
    case DMIS31_GPIO(DT_NODELABEL(spi2), cs_gpios):
#ifdef CONFIG_DMIS31_CAMERA_UART
    case DMIS31_PAD(DT_NODELABEL(uart2), group1, 0):
    case DMIS31_PAD(DT_NODELABEL(uart2), group2, 0):
#endif
    case DMIS31_PWM_PAD(DMIS31_BACKLIGHT):
#if DT_NODE_HAS_COMPAT(DT_CHOSEN(zephyr_display), dmi_nv3041a)
    case SPI(2): case SPI(3): case SPI(4):
    case DMIS31_GPIO(DT_CHOSEN(zephyr_display), reset_gpios):
#else
    case DMIS31_GPIO(DT_PATH(mipi_dbi), reset_gpios):
    case DMIS31_GPIO(DT_PATH(mipi_dbi), dc_gpios):
#endif
#if DT_HAS_CHOSEN(zephyr_touch)
    case DMIS31_GPIO(DT_CHOSEN(zephyr_touch), reset_gpios):
#endif
        break;
    }
}
