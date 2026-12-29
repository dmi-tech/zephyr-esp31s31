/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/app_version.h>
#include <zephyr/dfu/flash_img.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "voice_link.h"
#include "dmis31_update.h"

#define SECONDARY PARTITION_ID(slot1_partition)
#define MAX_SIZE (PARTITION_SIZE(slot1_partition) - CONFIG_MCUBOOT_UPDATE_FOOTER_SIZE - 4096)
BUILD_ASSERT(PARTITION_SIZE(slot0_partition) == PARTITION_SIZE(slot1_partition));
BUILD_ASSERT(PARTITION_OFFSET(slot1_partition) + PARTITION_SIZE(slot1_partition) <=
             PARTITION_OFFSET(storage_partition));

static bool newer(const uint8_t *header)
{
    uint32_t version = (uint32_t)header[20] << 24 | (uint32_t)header[21] << 16 |
                       sys_get_le16(header + 22);
    uint32_t current = (uint32_t)APP_VERSION_MAJOR << 24 | APP_VERSION_MINOR << 16 | APP_PATCHLEVEL;
    return version > current;
}

/* The protected TLV is bound by the MCUboot signature. Also check the profile
 * locally before asking the bootloader to run any candidate. */
static bool matches(uint32_t size)
{
    const struct flash_area *area;
    uint8_t h[32], tlv[8 + sizeof(DMIS31_IMAGE_ID) - 1];
    if (flash_area_open(SECONDARY, &area)) return false;
    bool ok = !flash_area_read(area, 0, h, sizeof h);
    if (ok) {
        uint32_t payload = sys_get_le32(h + 12);
        ok = sys_get_le32(h) == 0x96f3b83d && sys_get_le16(h+8) == sizeof h &&
             sys_get_le16(h+10) == sizeof tlv && newer(h) &&
             payload < size - sizeof h - sizeof tlv &&
             !flash_area_read(area, sizeof h + payload, tlv, sizeof tlv) &&
             sys_get_le16(tlv) == 0x6908 && sys_get_le16(tlv+2) == sizeof tlv &&
             sys_get_le16(tlv+4) == 0xa0 && sys_get_le16(tlv+6) == sizeof tlv - 8 &&
             !memcmp(tlv+8, DMIS31_IMAGE_ID, sizeof tlv - 8);
    }
    flash_area_close(area);
    return ok;
}

bool dmis31_update(const struct robot_profile *profile, const atomic_t *cancel)
{
    uint8_t buf[DMI_VOICE_MAX], digest[32];
    struct flash_img_context ctx = {0};
    bool ok = false;
    if (atomic_get(cancel) || !boot_is_img_confirmed() || mcuboot_swap_type() != BOOT_SWAP_TYPE_NONE ||
        flash_img_get_upload_slot() != SECONDARY ||
        !link_upgrade(profile, DMIS31_IMAGE_ID)) return false;
    if (atomic_get(cancel) || link_wait(buf, CONFIG_DMIS31_UPDATE_PACKET_MS) != 36) goto out;
    uint32_t size = sys_get_be32(buf);
    memcpy(digest, buf + 4, sizeof digest);
    if (size < 128 || size > MAX_SIZE || atomic_get(cancel)) goto out;
    struct flash_img_check check = {.match = digest, .clen = size};
    /* A reverted image remains in the secondary slot. Replaying it on
     * every automatic poll would inflict a permanent reboot cycle. */
    if (flash_img_check(&ctx, &check, SECONDARY) != -EILSEQ || atomic_get(cancel)) goto out;
    int64_t deadline = k_uptime_get() + (int64_t)CONFIG_DMIS31_UPDATE_SECONDS * MSEC_PER_SEC;
    for (uint32_t off = 0; off < size;) {
        if (atomic_get(cancel) || k_uptime_get() >= deadline) goto out;
        int64_t left = deadline - k_uptime_get();
        if (left <= 0) goto out;
        int n = link_wait(buf, MIN(left, CONFIG_DMIS31_UPDATE_PACKET_MS));
        if (n <= 0 || (uint32_t)n > size - off || atomic_get(cancel) ||
            k_uptime_get() >= deadline) goto out;
        if (!off) {
            /* Reject old releases before the first flash write. */
            if (n < 32 || sys_get_le32(buf) != 0x96f3b83d ||
                sys_get_le16(buf + 8) != 32 || !newer(buf) ||
                flash_img_init_id(&ctx, SECONDARY)) goto out;
        }
        off += n;
        if (flash_img_buffered_write(&ctx, buf, n, off == size)) goto out;
    }
    ok = flash_img_bytes_written(&ctx) == size && !flash_img_check(&ctx, &check, SECONDARY)
         && matches(size) && !atomic_get(cancel) && !boot_request_upgrade(BOOT_UPGRADE_TEST);
out:
    if (ctx.flash_area) flash_area_close(ctx.flash_area);
    link_close();
    return ok;
}
