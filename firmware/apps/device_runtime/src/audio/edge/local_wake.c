/* SPDX-License-Identifier: Apache-2.0 */
#include "local_wake.h"
#include <math.h>
#include <string.h>
#include "wake_model.inc"

_Static_assert(EDGE_DIM == 192 && EDGE_BANDS == 16, "wake feature shape");
_Static_assert(sizeof wake_sign == sizeof wake_weights / sizeof wake_weights[0], "wake outputs");

static float dot(const float *x, const float *y)
{
    float sum = 0;
    for (int i = 0; i < EDGE_DIM; i++) sum += x[i] * y[i];
    return sum;
}

void local_mic_gain(int16_t *pcm, int limit)
{
    /* One gain per frame. Never clip a loud voice, including INT16_MIN. */
    int peak = 1;
    for (int i = 0; i < EDGE_FRAME; ++i) {
        int sample = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (sample > peak) peak = sample;
    }
    int gain = peak >= 16384 ? 1 : 32767 / peak;
    if (gain > limit) gain = limit;
    if (gain > 1)
        for (int i = 0; i < EDGE_FRAME; ++i) pcm[i] *= gain;
}

bool wake_vector(edge_listener_t *l, int16_t *pcm, float *out)
{
    /* Estimate the ambient level while the codec settles. */
    local_mic_gain(pcm, 6);
    unsigned total = 0;
    for (int i = 0; i < EDGE_FRAME; ++i) {
        total += pcm[i] < 0 ? -pcm[i] : pcm[i];
    }
    bool voiced = edge_clean(&l->audio, pcm, NULL);
    if (l->audio.frames++ < 12) {
        l->audio.noise = fmaxf(25, .65f * l->audio.noise + .35f * total / EDGE_FRAME);
        return false;
    }
    if (l->segment.count >= EDGE_MAX && voiced)
        l->audio.noise += .05f * ((float)total / EDGE_FRAME - l->audio.noise);
    if (!edge_features(&l->segment, pcm, voiced, out)) return false;
    /* Remove part of the channel's constant spectral colour, then normalize. */
    for (int b = 0; b < EDGE_BANDS; b++) {
        float sum = 0;
        for (int j = b; j < EDGE_DIM; j += EDGE_BANDS) sum += out[j];
        for (int j = b; j < EDGE_DIM; j += EDGE_BANDS) out[j] -= sum * (.70f / EDGE_STEPS);
    }
    float norm = sqrtf(dot(out, out));
    if (!(norm > .001f)) return false;
    for (int j = 0; j < EDGE_DIM; j++) out[j] /= norm;
    return true;
}

bool wake_matches(const struct wake_samples *samples, const float *features)
{
    if (samples->count == WAKE_EXAMPLES) {
        unsigned strong = 0, consistent = 0;
        for (unsigned k = 0; k < WAKE_EXAMPLES; k++) {
            float similarity = dot(features, samples->examples[k]);
            if (similarity >= .86f) strong++;
            if (similarity >= .80f) consistent++;
        }
        if (strong >= 2 || consistent == WAKE_EXAMPLES) return true;
    }
    float score = 0;
    for (unsigned k = 0; k < sizeof wake_sign; k++) {
        const int8_t *row = wake_weights[k];
        float value = row[EDGE_DIM];
        for (int i = 0; i < EDGE_DIM; ++i) value += features[i] * row[i];
        if (value > 0) score += wake_sign[k] * value;
    }
    return score >= 50.f;
}

bool wake_teach(struct wake_samples *samples, const float *features)
{
    if (samples->count >= WAKE_EXAMPLES || !(dot(features, features) > .99f)) return false;
    for (unsigned i = 0; i < samples->count; ++i)
        if (dot(samples->examples[i], features) < .75f) return false;
    memcpy(samples->examples[samples->count++], features, sizeof samples->examples[0]);
    return true;
}
