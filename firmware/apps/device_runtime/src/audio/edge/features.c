#include "dmi_edge.h"
#include "edge_math.h"

// Three Goertzel bins per band. Both the trainer and the firmware use this
// implementation, including endpoint detection and length normalization.
static void spectrum(const int16_t *pcm, float *out)
{
    static const unsigned hz[EDGE_BANDS] = {160,  240,  330,  430,  550,  690,  850,  1040,
                                            1270, 1540, 1880, 2300, 2800, 3470, 4400, 5700};
    float mean = 0;
    for (int b = 0; b < EDGE_BANDS; ++b) {
        float power = 1.e7f;
        for (int k = -1; k <= 1; ++k) {
            float frequency = hz[b] + k * (30 + .05f * hz[b]);
            float c = 2 * cosf(.00039269908f * frequency), p = 0, q = 0;
            for (int i = 0; i < EDGE_FRAME; ++i) {
                float value = pcm[i] + c * p - q;
                q = p;
                p = value;
            }
            power += fmaxf(0, p * p + q * q - c * p * q);
        }
        out[b] = logf(power);
        mean += out[b];
    }
    for (int b = 0; b < EDGE_BANDS; ++b)
        out[b] -= mean / EDGE_BANDS;
}

bool edge_features(edge_segment_t *s, const int16_t *pcm, bool voiced, float *out)
{
    if (!voiced && !s->count)
        return false;
    if (s->count < EDGE_MAX)
        spectrum(pcm, s->bands[s->count]);
    if (voiced) {
        s->quiet = 0;
        if (s->voiced < EDGE_MAX)
            s->voiced++;
    } else
        ++s->quiet;
    // Ignore the entire overlong segment until a quiet boundary.
    if (s->count < EDGE_MAX)
        ++s->count;
    if (s->quiet < 12)
        return false;
    unsigned n = s->count - s->quiet;
    bool valid = s->count < EDGE_MAX && s->voiced >= 7 && n >= EDGE_STEPS;
    s->count = s->quiet = s->voiced = 0;
    if (!valid)
        return false;
    float energy = 0;
    for (unsigned t = 0; t < EDGE_STEPS; ++t) {
        unsigned first = t * n / EDGE_STEPS, end = (t + 1) * n / EDGE_STEPS;
        for (unsigned b = 0; b < EDGE_BANDS; ++b) {
            float sum = 0;
            for (unsigned j = first; j < end; j++)
                sum += s->bands[j][b];
            float v = sum / (end - first);
            out[t * EDGE_BANDS + b] = v;
            energy += v * v;
        }
    }
    if (energy < 1)
        return false;
    float gain = 1 / sqrtf(energy);
    for (int j = 0; j < EDGE_DIM; j++)
        out[j] *= gain;
    return true;
}
