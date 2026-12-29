#include "dmi_edge.h"
#include "edge_math.h"

static float reference(const edge_audio_t *a, unsigned lag)
{
    return a->ref[(a->pos - 1u - lag) % EDGE_HISTORY];
}

// Locate the strongest reflection up to 40 ms behind playback. Sample only
// every fourth mic sample for this search. Weak correlation means double-talk.
void edge_echo_reset(edge_audio_t *a)
{
    memset(a->ref, 0, sizeof a->ref);
    memset(a->filter, 0, sizeof a->filter);
    a->pos = a->delay = a->frames = a->peak = 0;
    a->aligned = false;
}

static bool align_ref(edge_audio_t *a, const int16_t *pcm, bool search)
{
    float best = 0, energy = 1;
    unsigned peak = 0;
    for (unsigned i = 0; i < EDGE_FRAME; i += 4)
        energy += (float)pcm[i] * pcm[i];
    if (!search && !a->aligned) return false;
    unsigned last = search ? EDGE_HISTORY - EDGE_FRAME - EDGE_TAPS : a->peak;
    for (unsigned d = search ? 0 : a->peak; d <= last; ++d) {
        float dot = 0, power = 1;
        for (unsigned i = 0; i < EDGE_FRAME; i += 4) {
            float x = reference(a, EDGE_FRAME - 1 - i + d);
            dot += x * pcm[i];
            power += x * x;
        }
        if (dot * dot > best * power) {
            best = dot * dot / power;
            peak = d;
        }
    }
    /* During double-talk, keep subtracting the trained echo but never learn
     * the near-end voice. Check the selected lag between full searches. */
    if (best <= 0.32f * energy) return false;
    a->peak = peak;
    if (!a->aligned || peak < a->delay || peak >= a->delay + EDGE_TAPS) {
        a->delay = peak > 12 ? peak - 12 : 0;
        memset(a->filter, 0, sizeof a->filter);
    }
    a->aligned = true;
    return true;
}

// Adaptive FIR (normalized LMS), DC removal and a smoothed noise gate. Playback
// is the actual mono PCM submitted to the codec. No reference in half duplex.
bool edge_clean(edge_audio_t *a, int16_t *pcm, const int16_t *playback)
{
    bool adapt = false;
    if (playback) {
        for (unsigned i = 0; i < EDGE_FRAME; i++)
            a->ref[a->pos++ % EDGE_HISTORY] = playback[i];
        adapt = align_ref(a, pcm, (a->frames++ % 8) == 0);
    } else if (a->frames) {
        edge_echo_reset(a);
    }
    float level = 0;
    for (unsigned i = 0; i < EDGE_FRAME; i++) {
        float v = pcm[i];
        if (playback) {
            unsigned start = EDGE_FRAME - 1 - i + a->delay;
            float echo = 0, norm = 1.e6f;
            for (unsigned j = 0; j < EDGE_TAPS; ++j) {
                float x = reference(a, start + j);
                echo += a->filter[j] * x;
                norm += x * x;
            }
            v -= echo;
            if (adapt && v * v < norm * .18f) {
                float k = .35f * v / norm;
                for (unsigned j = 0; j < EDGE_TAPS; ++j)
                    a->filter[j] += k * reference(a, start + j);
            }
        }
        a->dc += .022f * (v - a->dc);
        v = fminf(32767, fmaxf(-32768, v - a->dc));
        level += fabsf(v);
        pcm[i] = (int16_t)v;
    }
    level /= EDGE_FRAME;
    if (a->noise == 0)
        a->noise = 75;
    if (level < 2.2f * a->noise + 75)
        a->noise = fmaxf(25, a->noise + (level - a->noise) * .06f);
    bool speech = level > fmaxf(205, 2.4f * a->noise);
    float gain = speech ? 1 : .12f;
    for (unsigned i = 0; i < EDGE_FRAME; ++i) {
        a->gain += (gain - a->gain) * .045f;
        pcm[i] = (int16_t)(pcm[i] * a->gain);
    }
    return speech;
}
