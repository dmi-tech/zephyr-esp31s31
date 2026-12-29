/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct net_if;

enum { RX_TRACE_WINDOW_MS = CONFIG_DMIS31_RX_SECONDS * 1000,
       RX_TRACE_PERIOD_MS = CONFIG_DMIS31_RX_PERIOD_MS };

static inline bool rx_peer_valid(const uint8_t addr[6], const uint8_t own[6])
{
    unsigned any = 0, different = 0;
    for (int i = 0; i < 6; ++i) {
        any |= addr[i];
        different |= addr[i] ^ own[i];
    }
    return any && different && !(addr[0] & 1);
}

static inline bool rx_trace_due(int64_t now, int64_t due, bool active, bool up)
{
    return active && up && now >= due && now < RX_TRACE_WINDOW_MS;
}

void rx_trace_start(struct net_if *iface);
void rx_trace_stop(void);
void rx_trace_report(int64_t now, unsigned speed, bool full, unsigned drops,
                     unsigned headers, unsigned matches);
