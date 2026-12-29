/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <bootutil/bootutil.h>
#include <nsi_main.h>
#include "do_boot.h"

void do_boot(const struct boot_rsp *rsp)
{
    const struct image_version *v = &rsp->br_hdr->ih_ver;
    printk("SIM boot %u.%u.%u\n", v->iv_major, v->iv_minor, v->iv_revision);
    nsi_exit(0);
}
