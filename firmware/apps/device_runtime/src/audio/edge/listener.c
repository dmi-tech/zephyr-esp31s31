#include "dmi_edge.h"
#include "keywords.h"
#include <stddef.h>

// The phone opens a network conversation after a wake. The robot instead
// opens a short local command window and keeps its trained operating point.
#ifndef DMI_EDGE_WAKE_SCORE
#define DMI_EDGE_WAKE_SCORE .78f
#endif
#ifndef DMI_EDGE_WAKE_MARGIN
#define DMI_EDGE_WAKE_MARGIN .018f
#endif

edge_word_t edge_predict(const float *features)
{
    float best = -2, second = -2;
    edge_word_t word = EDGE_UNKNOWN;
    for (int i = 0; i < EDGE_CLASSES; ++i) {
        float score = 0;
        for (int j = 0; j < EDGE_DIM; ++j)
            score += features[j] * edge_weights[i][j];
        score /= 127;
        if (score > best) {
            second = best;
            best = score;
            word = (edge_word_t)i;
        } else if (score > second)
            second = score;
    }
    float margin = word == EDGE_WAKE ? DMI_EDGE_WAKE_MARGIN : .018f;
    float score = word == EDGE_WAKE ? DMI_EDGE_WAKE_SCORE : .78f;
    return best >= score && best - second >= margin ? word : EDGE_UNKNOWN;
}

edge_word_t edge_listen(edge_listener_t *listener, int16_t *pcm)
{
    if (listener->window)
        --listener->window;
    float features[EDGE_DIM];
    bool voiced = edge_clean(&listener->audio, pcm, NULL);
    if (!edge_features(&listener->segment, pcm, voiced, features))
        return EDGE_UNKNOWN;
    edge_word_t result = edge_predict(features);
    if (result == EDGE_WAKE)
        listener->window = 200; // four seconds, one local command
    else if (!listener->window)
        return EDGE_UNKNOWN;
    else if (result != EDGE_UNKNOWN)
        listener->window = 0;
    return result;
}
