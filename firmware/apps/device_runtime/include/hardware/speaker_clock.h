/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Only the codec owner writes to the TX slab. A successful submission
 * followed by a depth sample lets us retire the oldest released blocks.
 * Priming silence precedes every tracked block, so a depth larger than
 * count never advances the source clock. No PCM or text is stored here. */
struct speaker_clock {
    void (*retired)(unsigned samples);
    uint16_t sizes[CONFIG_DMIS31_SPEAKER_BLOCKS + 1];
    unsigned head, count, pending;
};

static inline bool speaker_submitted(struct speaker_clock *c, unsigned depth,
                                     unsigned samples, bool restarted)
{
    if (!c || !c->retired) return true;
    if (depth > CONFIG_DMIS31_SPEAKER_BLOCKS || samples > UINT16_MAX) return false;
    if (restarted) {
        /* DROP also releases memory. Never count discarded samples as played. */
        if (c->pending) return false;
        c->count = 0;
    }
    const unsigned capacity = sizeof(c->sizes) / sizeof(c->sizes[0]);
    c->sizes[(c->head + c->count) % capacity] = (uint16_t)samples;
    c->count++;
    c->pending += samples;
    while (c->count > depth) {
        unsigned n = c->sizes[c->head];
        c->head = (c->head + 1) % capacity;
        c->count--;
        c->pending -= n;
        if (n) c->retired(n);
    }
    return true;
}
