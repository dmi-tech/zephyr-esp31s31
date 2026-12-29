/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "voice_session.h"
#include "robot_profile.h"

/* The wire header, routed mode and frame count precede the UTF-8 cue. */
struct speech_cue {
    uint16_t frames, len;
    bool lesson;
    uint8_t text[DMI_VOICE_MAX - DMI_VOICE_HEADER - 3];
};

void companion_button(int flags);
void companion_lesson(void);
int ui_init(const struct robot_profile *p);
#if defined(CONFIG_DMIS31_USB_CLOCK) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0
unsigned ui_boot_pixels(void);
#endif
void ui_sync(void);
void ui_avatar(const struct avatar *a, const uint8_t *ix);
void ui_state(dmi_face_state_t state, unsigned mood);
void ui_pcm(const uint8_t *pose, uint8_t level);
void ui_speech(const struct speech_cue *cue, unsigned remaining,
               const uint8_t *metadata, uint8_t level, unsigned mood);
void ui_text(bool ai, const uint8_t *data, size_t n, unsigned ms, bool lesson);
void ui_clear(void);
void ui_notice(const char *text);
enum caption_action { CHAT_CC = 1, LESSON_CC, SIZE_CC };
void ui_caption(enum caption_action action);
