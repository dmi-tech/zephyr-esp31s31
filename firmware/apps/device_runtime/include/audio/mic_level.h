/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* Q8 gain, owned by one RX stream. Calibration only retains an amplitude. */
struct mic_level {
    uint32_t floor, gain;
};

static inline uint32_t mic_mean(const int16_t *pcm, size_t count, uint32_t *peak)
{
    uint32_t total = 0;
    *peak = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t v = pcm[i] < 0 ? -(int32_t)pcm[i] : pcm[i];
        total += v;
        if (*peak < v) *peak = v;
    }
    return count ? total / count : 0;
}

static inline void mic_level_begin(struct mic_level *s, const int16_t *warm, size_t count)
{
    uint32_t ignored;
    s->floor = mic_mean(warm, count, &ignored);
    s->gain = 0;
}

static inline void mic_level_apply(struct mic_level *s, int16_t *pcm, size_t count)
{
    enum { unity = 1 << 8 };
    uint32_t peak;
    uint32_t mean = mic_mean(pcm, count, &peak);
    if (mean * 10 <= s->floor * CONFIG_DMIS31_MIC_NOISE_RATIO ||
        mean * CONFIG_DMIS31_MIC_GAIN_MAX <= CONFIG_DMIS31_VAD_LEVEL) {
        /* No gain in quiet frames. Follow a falling ambient level without
         * raising the noise floor during actual speech. */
        if (mean < s->floor)
            s->floor = (s->floor * (CONFIG_DMIS31_MIC_GAIN_RISE - 1) + mean)
                / CONFIG_DMIS31_MIC_GAIN_RISE;
        s->gain = 0;
        return;
    }
    uint32_t wanted = CONFIG_DMIS31_MIC_GAIN_TARGET * unity / mean;
    uint32_t headroom = INT16_MAX * unity / peak;
    if (wanted > CONFIG_DMIS31_MIC_GAIN_MAX * unity)
        wanted = CONFIG_DMIS31_MIC_GAIN_MAX * unity;
    if (wanted > headroom) wanted = headroom;
    if (wanted < unity) wanted = unity;
    if (!s->gain || wanted < s->gain) s->gain = wanted;
    else s->gain += (wanted - s->gain) / CONFIG_DMIS31_MIC_GAIN_RISE;
    for (size_t i = 0; i < count; ++i)
        pcm[i] = (int32_t)pcm[i] * (int32_t)s->gain / unity;
}
