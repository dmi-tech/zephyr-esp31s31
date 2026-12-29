/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

/* Included only by an explicitly opted-in acceptance image. The signed
 * plan supplies all speaker frequencies, levels and lengths. The sequence
 * is a synchronizer, never a substitute for device authorization. */
enum {
    marker_notes = ARRAY_SIZE(check_bins[0]),
    marker_frames = marker_notes * CHECK_TONE_FRAMES,
};

struct acoustic_gate {
    /* The rolling window keeps the strongest bin and level only, never PCM. */
    uint8_t bin[marker_frames];
    float level[marker_frames];
    unsigned cursor, seen, skip, best_prefix;
    float gain;
};

/* Evaluate each half independently so an unrelated impulse cannot hide a
 * clean tone in the other half. Keep only one vote per complete period. */
static unsigned acoustic_half(const int16_t *mic, unsigned turn, float *level)
{
    const size_t span = CHECK_PERIOD / 2;
    float energy = 0, best = 0;
    unsigned bin = marker_notes;
    *level = 0;
    for (size_t j = 0; j < span; ++j) {
        float x = mic[j];
        energy += x * x;
        *level += x < 0 ? -x : x;
    }
    *level /= span;
    if (*level < 3) return bin;
    for (unsigned i = 0; i < marker_notes; ++i) {
        float coefficient = check_bins[turn][i], u = 0, v = 0;
        for (size_t j = 0; j < span; ++j) {
            float y = mic[j] + coefficient * u - v;
            v = u;
            u = y;
        }
        float peak = u * u + v * v - coefficient * u * v;
        if (peak > best) {
            best = peak;
            bin = i;
        }
    }
    return 2 * best < .12f * span * energy ? marker_notes : bin;
}

static unsigned acoustic_bin(const int16_t *mic, unsigned turn, float *level)
{
    float left, right;
    unsigned first = acoustic_half(mic, turn, &left);
    unsigned last = acoustic_half(mic + CHECK_PERIOD / 2, turn, &right);
    if (first == marker_notes) {
        *level = right;
        return last;
    }
    *level = last == first ? (left + right) * 0.5f : left;
    /* A conflicting tone is an ambiguous boundary, never two votes. */
    return last == marker_notes || first == last ? first : marker_notes;
}

static bool acoustic_ready(struct acoustic_gate *g, unsigned turn, const int16_t *mic)
{
    if (g->gain) {
        if (!g->skip) return true;
        --g->skip;
        return false;
    }
    g->bin[g->cursor] = acoustic_bin(mic, turn, &g->level[g->cursor]);
    g->cursor = (g->cursor + 1) % marker_frames;
    if (g->seen < marker_frames) ++g->seen;
    if (g->seen < marker_frames) return false;

    /* Check the whole cadence at once. A delayed onset or a notch in one
     * tone cannot shift the expected times of the following tones. Skip
     * boundary periods shared by two tones. Every slot must match. */
    enum { interior = CHECK_TONE_FRAMES - 2, required = (interior + 1) / 2 };
    float strength = 0;
    for (unsigned i = 0; i < marker_notes; ++i) {
        unsigned hits = 0;
        float sum = 0;
        for (unsigned j = 1; j <= interior; ++j) {
            unsigned pos = (g->cursor + i * CHECK_TONE_FRAMES + j) % marker_frames;
            if (g->bin[pos] == i) {
                ++hits;
                sum += g->level[pos];
            }
        }
        if (hits < required) return false;
        if (i + 1 > g->best_prefix) g->best_prefix = i + 1;
        strength += sum / hits;
    }
    /* At earliest detection the last slot has matched 'required' periods
     * and the excluded end period has elapsed. Allow another period for
     * the asynchronous speaker and microphone frame boundaries. */
    g->skip = CHECK_TONE_FRAMES - required;
    float gain = CHECK_TARGET_LEVEL * marker_notes / strength;
    g->gain = gain < 1 ? 1 : MIN(gain, CHECK_GAIN_LIMIT);
    return false;
}

static void acoustic_copy(const struct acoustic_gate *g, int16_t *out,
                          const int16_t *mic, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        float x = mic[i] * g->gain;
        out[i] = x < INT16_MIN ? INT16_MIN : x > INT16_MAX ? INT16_MAX : (int16_t)x;
    }
}
