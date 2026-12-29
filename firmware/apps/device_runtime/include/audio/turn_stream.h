/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "dmi_audio.h"
#include <stdint.h>

/* One worker owns the codec. Network requests change only at frame boundaries. */
enum turn_phase { TURN_RX, TURN_WAIT, TURN_TX, TURN_END, TURN_QUIET, TURN_REARM };
struct turn_stream {
    atomic_int phase;
    bool (*running)(void);
    bool (*capture)(const int16_t *pcm);
    bool (*play)(int16_t *pcm);
    void (*wait)(void);
    int (*listen)(int ms, int (*sink)(void *, const int16_t *, int), void *ctx);
    int (*speak)(int (*src)(void *, int16_t *, int), void *ctx);
};

int turn_stream_run(struct turn_stream *port);
