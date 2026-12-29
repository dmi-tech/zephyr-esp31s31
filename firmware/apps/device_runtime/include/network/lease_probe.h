/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* Observe only this Ethernet client's BOOTREPLY headers. No packet copy,
 * no changes to the stack's cursor, no option parsing or lease decisions. */
static inline bool lease_reply_header(const uint8_t *p, size_t n,
                                      const uint8_t *client, size_t client_len)
{
    if (!p || !client || client_len != 6 || n < 14 + 20 ||
        p[12] != 8 || p[13] != 0 || (p[14] >> 4) != 4 || p[23] != 17)
        return false;
    size_t ihl = (p[14] & 15U) * 4U;
    if (ihl < 20 || n < 14 + ihl + 8 + 34 || (p[20] & 0x1f) || p[21])
        return false;
    const uint8_t *udp = p + 14 + ihl;
    const uint8_t *bootp = udp + 8;
    return udp[0] == 0 && udp[1] == 67 && udp[2] == 0 && udp[3] == 68 &&
           bootp[0] == 2 && bootp[1] == 1 && bootp[2] == client_len &&
           !memcmp(bootp + 28, client, client_len);
}
