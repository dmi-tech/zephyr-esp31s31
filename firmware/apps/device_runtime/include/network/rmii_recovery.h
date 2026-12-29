/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* RTL8201F datasheet, page 7 register 16, receive timing bits [7:4].
 * Leave the clock source, TX offset, CRS_DV and reserved bits alone. */
enum {
    RTL_PAGE_SELECT = 31, RTL_RMII_PAGE = 7, RTL_RMSR = 16,
    RTL_RMII_MODE = 1 << 3, RTL_RX_SHIFT = 4, RTL_RX_STEPS = 16,
    RTL_RX_MASK = (RTL_RX_STEPS - 1) << RTL_RX_SHIFT,
    RTL8201F_ID1 = 0x001c, RTL8201F_ID2 = 0xc816,
};

static inline uint16_t rmii_setting(uint16_t original, unsigned step)
{
    unsigned saved = (original & RTL_RX_MASK) >> RTL_RX_SHIFT;
    unsigned next = (saved + RTL_RX_STEPS - step) % RTL_RX_STEPS;
    return (original & ~RTL_RX_MASK) | (next << RTL_RX_SHIFT);
}

enum rx_action { RX_WAIT, RX_NEXT, RX_RESTORE, RX_FINISH };
struct rx_window {
    int64_t since;
    unsigned step;
    uint32_t good, crc;
};

static inline void rmii_reset_window(struct rx_window *w, int64_t now,
                                     uint32_t good, uint32_t crc)
{
    w->since = now;
    w->good = good;
    w->crc = crc;
}

/* Only a continuous CRC-only window justifies leaving the board setting.
 * No packets or a slow DHCP server must never start a sweep. */
static inline enum rx_action rmii_evaluate(const struct rx_window *w, int64_t now,
                                           bool link10, uint32_t good, uint32_t crc)
{
    bool clean = good - w->good >= CONFIG_DMIS31_RMII_SAMPLES && crc == w->crc;
    if (!link10 && w->step) return RX_RESTORE;
    if (now >= CONFIG_DMIS31_RMII_LIMIT_MS)
        return w->step && !clean ? RX_RESTORE : RX_FINISH;
    if (!link10 || now - w->since < CONFIG_DMIS31_RMII_WINDOW_MS) return RX_WAIT;
    if (w->step && clean) return RX_FINISH;
    if (!w->step && (good != w->good || crc - w->crc < CONFIG_DMIS31_RMII_SAMPLES))
        return RX_WAIT;
    if (w->step && good == w->good && crc == w->crc) return RX_RESTORE;
    if (w->step && good - w->good + (crc - w->crc) < CONFIG_DMIS31_RMII_SAMPLES)
        return RX_WAIT;
    return w->step + 1 == RTL_RX_STEPS ? RX_RESTORE : RX_NEXT;
}

struct net_if;
void rmii_begin(struct net_if *iface);
void rmii_finish(void);
void rmii_poll(int64_t now, bool link10);
unsigned rmii_crc_count(void);
unsigned rmii_attempts(void);
