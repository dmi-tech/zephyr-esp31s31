/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "dmi_edge.h"

enum { WAKE_EXAMPLES = 3 };
struct wake_samples {
    float examples[WAKE_EXAMPLES][EDGE_DIM];
    unsigned count;
};

/* Caller owns the PCM and discards it after each frame. No I/O here. */
void local_mic_gain(int16_t *pcm, int limit);
bool wake_vector(edge_listener_t *listener, int16_t *pcm, float *out);
bool wake_matches(const struct wake_samples *samples, const float *features);
bool wake_teach(struct wake_samples *samples, const float *features);
