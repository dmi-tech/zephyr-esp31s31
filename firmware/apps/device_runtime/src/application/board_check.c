/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/multi_heap/shared_multi_heap.h>
#include <zephyr/sys/printk.h>
#include <string.h>

int main(void)
{
    uint32_t reason = 0;
    int status = hwinfo_get_reset_cause(&reason);
    printk("DMIS31 reset cause=%x status=%d\n", reason, status);
    const struct device *flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
    const size_t span = DT_REG_SIZE(DT_CHOSEN(zephyr_flash));
    uint32_t probe;
    int rc = device_is_ready(flash) ?
        flash_read(flash, span - sizeof(probe), &probe, sizeof(probe)) : -ENODEV;
    /* The pinned flash driver has no get_size(). Reading the last word tests
     * addressability, not the physical JEDEC capacity. Never print its value. */
    printk("DMIS31 flash last-word read=%d declared=%zu\n", rc, span);
    if (rc) return rc;
    const size_t size = 256 * 1024;
    volatile uint8_t *ram = shared_multi_heap_alloc(SMH_REG_ATTR_EXTERNAL, size);
    if (!ram) return -ENOMEM;
    for (size_t i = 0; i < size; i++) ram[i] = (i ^ (i >> 8) ^ (i >> 16)) & 255;
    for (size_t i = 0; i < size; i++) {
        if (ram[i] != ((i ^ (i >> 8) ^ (i >> 16)) & 255)) {
            rc = -EIO;
            break;
        }
    }
    shared_multi_heap_free((void *)ram);
    printk("DMIS31 PSRAM test=%d bytes=%zu\n", rc, size);
    if (!rc) printk("DMIS31 boot ok\n");
    return rc;
}
