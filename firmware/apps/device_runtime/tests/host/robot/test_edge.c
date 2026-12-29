#include "dmi_edge.h"
#include "local_wake.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 1234;
static int noise(int amplitude)
{
    seed = seed * 1664525U + 1013904223U;
    return (int)(seed >> 16) % (amplitude * 2) - amplitude;
}

static void test_standby(void)
{
    edge_listener_t listener = {0};
    struct wake_samples samples = {0};
    int16_t pcm[EDGE_FRAME];
    float vector[EDGE_DIM] = {0}, other[EDGE_DIM] = {0};
    assert(!wake_teach(&samples, vector));
    memset(pcm, 0, sizeof pcm);
    pcm[0] = INT16_MIN;
    pcm[1] = INT16_MAX;
    local_mic_gain(pcm, 4);
    assert(pcm[0] == INT16_MIN && pcm[1] == INT16_MAX);
    pcm[0] = -140;
    pcm[1] = 165;
    local_mic_gain(pcm, 4);
    assert(pcm[0] == -560 && pcm[1] == 660);
    for (int frame = 0; frame < 120; ++frame) {
        for (int i = 0; i < EDGE_FRAME; ++i) pcm[i] = (i % 2 ? 7 : -7);
        assert(!wake_vector(&listener, pcm, vector));
    }
    assert(listener.segment.count == 0);
    vector[0] = other[1] = 1;
    assert(!wake_matches(&samples, vector));
    assert(wake_teach(&samples, vector));
    assert(!wake_teach(&samples, other));
    assert(wake_teach(&samples, vector));
    assert(!wake_matches(&samples, vector));
    assert(wake_teach(&samples, vector));
    assert(!wake_teach(&samples, vector));
    assert(wake_matches(&samples, vector));
    assert(!wake_matches(&samples, other));
    float similar[EDGE_DIM] = {.81f, .58643f};
    assert(wake_matches(&samples, similar));
    samples.examples[2][0] = 0;
    assert(!wake_matches(&samples, similar));
}

int main(void)
{
    test_standby();
    edge_audio_t a = {0};
    edge_listener_t l = {0};
    int16_t pcm[EDGE_FRAME], ref[EDGE_FRAME], past[1024] = {0};
    double before = 0, after = 0;
    for (int f = 0; f < 90; ++f) {
        for (int i = 0; i < EDGE_FRAME; ++i)
            pcm[i] = noise(165);
        assert(edge_listen(&l, pcm) == EDGE_UNKNOWN);
        for (int i = 0; i < EDGE_FRAME; ++i)
            assert(abs(pcm[i]) < 90);
    }
    for (int f = 0; f < 40; ++f) {
        for (int i = 0; i < EDGE_FRAME; i++) {
            unsigned t = f * EDGE_FRAME + i;
            ref[i] = noise(8200);
            past[t % 1024] = ref[i];
            pcm[i] = past[(t - 370) % 1024] / 2 + noise(65);
            if (f >= 20)
                before += pcm[i] * pcm[i];
        }
        edge_clean(&a, pcm, ref);
        if (f >= 20)
            for (int i = 0; i < EDGE_FRAME; i++)
                after += pcm[i] * pcm[i];
    }
    printf("Synthetic echo, lag 370 samples: %.1f dB reduction\n", 10 * log10(before / after));
    assert(after < before * .02);
    /* A nearby independent voice dominates the echo. No contamination of
     * the trained impulse response, even across a full lag search. */
    float frozen[EDGE_TAPS];
    assert(a.aligned);
    memcpy(frozen, a.filter, sizeof frozen);
    for (int f = 0; f < 12; ++f) {
        double input = 0, retained = 0;
        for (int i = 0; i < EDGE_FRAME; ++i) {
            ref[i] = noise(2500);
            pcm[i] = noise(12000);
            input += (double)pcm[i] * pcm[i];
        }
        assert(edge_clean(&a, pcm, ref));
        for (int i = 0; i < EDGE_FRAME; ++i) retained += (double)pcm[i] * pcm[i];
        assert(retained > input * .80);
        assert(memcmp(frozen, a.filter, sizeof frozen) == 0);
    }
    edge_echo_reset(&a);
    assert(!a.aligned && !a.frames && !a.pos && a.noise > 0);
    for (int i = 0; i < EDGE_TAPS; ++i) assert(a.filter[i] == 0);
    for (int i = 0; i < EDGE_HISTORY; ++i) assert(a.ref[i] == 0);
    memset(&a, 0, sizeof a);
    for (int i = 0; i < EDGE_FRAME; i++)
        pcm[i] = (int16_t)(sin(.15 * i) * 4000);
    assert(edge_clean(&a, pcm, NULL));
    assert(abs(pcm[200]) > 1800);
    float zeros[EDGE_DIM] = {0};
    assert(edge_predict(zeros) == EDGE_UNKNOWN);
    edge_segment_t s = {0};
    for (int i = 0; i < 200; i++)
        assert(!edge_features(&s, pcm, i < 180, zeros));
    assert(!s.count);
    l.window = 2;
    memset(pcm, 0, sizeof pcm);
    edge_listen(&l, pcm);
    edge_listen(&l, pcm);
    assert(!l.window);
    return 0;
}
