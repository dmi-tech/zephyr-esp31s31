/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Only sampled before the first address, never from the audio thread.
 * Silence alone must not reduce the advertised speeds. */
enum lan_action { LAN_KEEP, LAN_TRY_10, LAN_RESTORE };
struct lan_startup {
    unsigned speed, drops, fast_losses;
    enum lan_action last;
    int64_t deadline;
};

static inline enum lan_action lan_sample(struct lan_startup *s, int64_t now,
                                        unsigned speed, bool retry_allowed)
{
    if (s->speed && !speed) {
        s->drops++;
        if (s->speed == 100) s->fast_losses++;
    }
    s->speed = speed;
    if (retry_allowed && s->last == LAN_KEEP && s->fast_losses >= CONFIG_DMIS31_LAN_LOSSES) {
        s->deadline = now + CONFIG_DMIS31_LAN_RECOVERY_MS;
        return s->last = LAN_TRY_10;
    }
    if (retry_allowed && s->last == LAN_TRY_10 && !speed && now >= s->deadline)
        return s->last = LAN_RESTORE;
    return LAN_KEEP;
}

#ifdef CONFIG_DMIS31_DISCOVERY_REFRESH
struct discovery_window {
    int64_t deadline;
    uint32_t sent, received;
    bool spent, restarted;
};

/* The session thread samples the initial acquisition only. Require both
 * another transmission and ingress during one uninterrupted window. */
static inline bool discovery_due(struct discovery_window *w, int64_t now,
                                 bool eligible, uint32_t sent, uint32_t received)
{
    if (w->spent) return false;
    if (!eligible || !sent) {
        w->deadline = 0;
        return false;
    }
    if (!w->deadline) {
        w->sent = sent;
        w->received = received;
        w->deadline = now + CONFIG_DMIS31_DISCOVERY_REFRESH_MS;
    }
    return now >= w->deadline && sent != w->sent && received != w->received;
}
#endif
