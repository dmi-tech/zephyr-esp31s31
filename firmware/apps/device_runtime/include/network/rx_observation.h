/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "lease_probe.h"

/* Inspect Ethernet headers only. No payload, address or identifier leaves
 * the RX callback. Classifications are deliberately not exclusive. */
struct rx_observation {
    bool broadcast, multicast, tagged, arp, ipv4, tagged_reply;
};

static inline struct rx_observation rx_classify(const uint8_t *p, size_t size,
                                               const uint8_t *client, size_t client_len)
{
    struct rx_observation out = {0};
    static const uint8_t broadcast[] = {255, 255, 255, 255, 255, 255};
    enum { L2_BYTES = 14, TAG_BYTES = 4, ETH_IPV4 = 0x0800, ETH_ARP = 0x0806,
           ETH_VLAN = 0x8100, ETH_SERVICE_VLAN = 0x88a8 };
    if (!p || size < L2_BYTES) return out;
    out.broadcast = memcmp(p, broadcast, sizeof broadcast) == 0;
    out.multicast = !out.broadcast && (p[0] & 1U);
    for (;;) {
        const uint16_t type = ((uint16_t)p[12] << 8) | p[13];
        if (type != ETH_VLAN && type != ETH_SERVICE_VLAN) {
            out.ipv4 = type == ETH_IPV4;
            out.arp = type == ETH_ARP;
            /* lease_reply_header starts at EtherType, so moving the
             * view past tags does not change the client's BOOTP offset. */
            out.tagged_reply = out.tagged && out.ipv4 &&
                lease_reply_header(p, size, client, client_len);
            return out;
        }
        out.tagged = true;
        if (size < L2_BYTES + TAG_BYTES) return out;
        p += TAG_BYTES;
        size -= TAG_BYTES;
    }
}
