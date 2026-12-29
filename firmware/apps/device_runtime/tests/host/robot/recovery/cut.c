/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/drivers/flash/flash_simulator.h>
#include <nsi_main.h>
#include <stdlib.h>

static unsigned long remaining;

static int before_byte(const struct device *dev, off_t offset, uint8_t value)
{
    if (!--remaining) {
        printk("SIM interrupted\n");
        nsi_exit(0);
    }
    return value;
}

static int arm_cut(void)
{
    static const struct flash_simulator_cb cb = {.write_byte = before_byte};
    const char *limit = getenv("SIM_CUT_AFTER");
    if (limit && (remaining = strtoul(limit, NULL, 10))) {
        flash_simulator_set_callbacks(DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller)), &cb);
    }
    return 0;
}

SYS_INIT(arm_cut, APPLICATION, 90);
