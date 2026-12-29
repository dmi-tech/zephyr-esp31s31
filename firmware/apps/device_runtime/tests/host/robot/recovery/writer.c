/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/dfu/mcuboot.h>
#include <nsi_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dmis31_update.h"
#include "voice_link.h"

static FILE *wire;
static unsigned packets;
static atomic_t cancel;
static bool closed;

bool link_upgrade(const struct robot_profile *profile, const char *image)
{
    if (strcmp(image, DMIS31_IMAGE_ID)) return false;
    wire = fopen("download", "rb");
    return wire != NULL;
}

int link_wait(uint8_t *frame, int timeout_ms)
{
    if (packets == 4 && getenv("SIM_CANCEL")) atomic_set(&cancel, 1);
    return (int)fread(frame, 1, packets++ ? 1024 : 36, wire);
}

void link_close(void)
{
    fclose(wire);
    closed = true;
}

int main(void)
{
    const char *op = getenv("SIM_OP");
    static struct robot_profile profile;
    if (op && !strcmp(op, "write")) {
        bool ok = dmis31_update(&profile, &cancel);
        if (wire && !closed) nsi_exit(1);
        printk("SIM %s\n", ok ? "accepted" : "refused");
    } else if (op && !strcmp(op, "confirm")) {
        if (boot_is_img_confirmed() || boot_write_img_confirmed()) nsi_exit(2);
    }
    printk("SIM state %s swap %d\n", boot_is_img_confirmed() ? "confirmed" : "trial",
           mcuboot_swap_type());
    nsi_exit(0);
    return 0;
}
