/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Host and target use the S31 little-endian word order. These checks
 * detect mixups, not hostile writers. Physical USB access is trusted. */
#define UTC_MAGIC 0x31435455u /* UTC1 */
struct usb_clock_record {
    uint32_t magic, profile, utc, checksum;
};

static inline uint32_t usb_clock_take(struct usb_clock_record *slot,
                                      uint32_t profile,
                                      uint32_t (*crc)(const uint8_t *, size_t))
{
    if (slot->magic != UTC_MAGIC) return 0;
    struct usb_clock_record record = *slot;
    slot->magic = 0;
    slot->profile = slot->utc = slot->checksum = 0;
    if (slot->magic || record.profile != profile ||
        record.checksum != crc((const uint8_t *)&record, offsetof(struct usb_clock_record, checksum)))
        return 0;
    return record.utc;
}
