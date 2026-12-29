#pragma once
#include "dmi_face.h"
#include <lvgl.h>

/* Each half of the face has separate brow, eye and accent invalidations.
 * Cell boundaries scale with the atlas, independently of panel coordinates. */
enum {
    DMI_EYE_COLS = 2, DMI_EYE_ROWS = 3,
    DMI_EYE_CELLS = DMI_EYE_COLS * DMI_EYE_ROWS
};

// Own this struct for the lifetime of the viewport. Call from the LVGL thread
// or under the display lock.
typedef struct {
    lv_obj_t *canvas;
    lv_timer_t *timer;
    dmi_behavior_t behavior;
    lv_image_dsc_t image;
    uint16_t *pixels;
    lv_area_t eye_area[DMI_EYE_CELLS], mouth_area;
    uint32_t top, bottom;
    int x, y;
    uint8_t id, vowel, tint, style;
    bool quiet, no_gaze;
    uint16_t tempo;
} dmi_face_view_t;

void dmi_face_attach(dmi_face_view_t *view, lv_obj_t *parent);
/* Enter a state without painting an intermediate pose before a PCM sample. */
void dmi_face_begin(dmi_face_view_t *view, dmi_face_state_t state, unsigned mood);
void dmi_face_show(dmi_face_view_t *view, dmi_face_state_t state, unsigned mood);
void dmi_face_level(dmi_face_view_t *view, uint8_t level);
void dmi_face_tint(dmi_face_view_t *view, uint8_t tint);
void dmi_face_lcd(dmi_face_view_t *v, uint8_t id, uint8_t vowel, uint8_t level);
