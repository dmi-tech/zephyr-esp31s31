/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <lvgl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Preserve the S31P/CC.BIN octet format. Only the robot has a visible lane.
 * The largest R1 body is 1536 bytes minus its 32 byte header. */
enum { DMI_CC_OFF, DMI_CC_AI, DMI_CC_USER, DMI_CC_BOTH, DMI_CC_MAX = 1504 };
typedef bool (*dmi_cc_save_t)(uint8_t);
typedef struct {
    lv_obj_t *line;
    uint8_t pref[2], scale, locale, session_font;
    bool lesson, unsaved;
    uint32_t start, duration;
    uint16_t width, length, glyphs, page_end, next;
    char text[DMI_CC_MAX + 1];
    dmi_cc_save_t save;
} dmi_subtitles_t;

const lv_font_t *dmi_cc_font(unsigned scale);
void dmi_cc_attach(dmi_subtitles_t *cc, lv_obj_t *screen, uint8_t config, dmi_cc_save_t save);
void dmi_cc_locale(dmi_subtitles_t *cc, const char *locale);
void dmi_cc_lesson(dmi_subtitles_t *cc, bool lesson);
void dmi_cc_line(dmi_subtitles_t *cc, bool ai, const uint8_t *text, size_t len, uint32_t ms);
/* Streamed lines use an explicit playback cursor. Local lessons use elapsed ms. */
void dmi_cc_progress(dmi_subtitles_t *cc, unsigned elapsed, unsigned total);
void dmi_cc_clear(dmi_subtitles_t *cc);
const char *dmi_cc_cycle(dmi_subtitles_t *cc, bool size);
