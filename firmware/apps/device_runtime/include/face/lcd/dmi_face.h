#pragma once

#include <stdint.h>

// The first six values are also the voice transport states. The last four are
// local expressions only. A smile must never change the microphone state.
typedef enum {
    DMI_FACE_IDLE,
    DMI_FACE_LISTENING,
    DMI_FACE_THINKING,
    DMI_FACE_SPEAKING,
    DMI_FACE_OFFLINE,
    DMI_FACE_ERROR,
    DMI_FACE_HAPPY,
    DMI_FACE_CURIOUS,
    DMI_FACE_CONFUSED,
    DMI_FACE_SLEEPING,
    DMI_FACE_COUNT
} dmi_face_state_t;

enum { DMI_FACE_SLEEP_MS = 60000, DMI_FACE_TICK_MS = 33 };

typedef struct {
    dmi_face_state_t state;
    uint32_t since, last_audio;
    uint8_t mood, level;
    int8_t direction;
    uint16_t hold, blink, duration;
} dmi_behavior_t;

typedef struct {
    dmi_face_state_t expression;
    int gaze_x, gaze_y, eye_height, tilt, lift, jaw, pulse;
    uint32_t color;
} dmi_pose_t;

void dmi_behavior_enter(dmi_behavior_t *b, dmi_face_state_t state, unsigned mood, uint32_t now);
void dmi_behavior_audio(dmi_behavior_t *b, uint8_t level, uint32_t now);
void dmi_behavior_look(dmi_behavior_t *b, int direction, uint32_t now);
dmi_pose_t dmi_behavior_pose(const dmi_behavior_t *b, uint32_t now);
uint8_t dmi_face_pcm_level(const int16_t *samples, unsigned count, unsigned stride);
unsigned dmi_face_audio_pose(const uint8_t *metadata, uint8_t level);
