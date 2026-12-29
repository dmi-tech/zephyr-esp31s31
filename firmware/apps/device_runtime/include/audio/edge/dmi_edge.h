#pragma once
#include <stdbool.h>
#include <stdint.h>

// 16 kHz mono. All state is caller-owned and reset when the microphone closes.
enum {
    EDGE_FRAME = 320,
    EDGE_TAPS = 64,
    EDGE_HISTORY = 1024,
    EDGE_BANDS = 16,
    EDGE_STEPS = 12,
    EDGE_DIM = EDGE_BANDS * EDGE_STEPS,
    EDGE_MAX = 80
};
typedef struct {
    float ref[EDGE_HISTORY], filter[EDGE_TAPS], noise, dc, gain;
    unsigned pos, delay, frames, peak;
    bool aligned;
} edge_audio_t;

typedef struct {
    float bands[EDGE_MAX][EDGE_BANDS];
    unsigned count, quiet, voiced;
} edge_segment_t;

typedef enum {
    EDGE_UNKNOWN,
    EDGE_WAKE,
    EDGE_LOUDER,
    EDGE_SOFTER,
    EDGE_SLEEP,
    EDGE_STOP,
    EDGE_SMILE,
    EDGE_LEFT,
    EDGE_RIGHT,
    EDGE_CLASSES
} edge_word_t;

void edge_echo_reset(edge_audio_t *a);
bool edge_clean(edge_audio_t *a, int16_t *pcm, const int16_t *playback);
bool edge_features(edge_segment_t *segment, const int16_t *pcm, bool voiced, float *features);
edge_word_t edge_predict(const float *features);
typedef struct {
    edge_audio_t audio;
    edge_segment_t segment;
    unsigned window;
} edge_listener_t;
edge_word_t edge_listen(edge_listener_t *listener, int16_t *pcm);
