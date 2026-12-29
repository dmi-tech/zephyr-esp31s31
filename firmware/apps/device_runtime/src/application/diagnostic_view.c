/* SPDX-License-Identifier: Apache-2.0 */
#include <lvgl.h>
#include "diagnostic_view.h"

static lv_obj_t *values[CHECK_COUNT];

static lv_obj_t *line(const char *text, int y, uint32_t color, bool right, bool title)
{
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, title ? &lv_font_montserrat_20 : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_align(label, right ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, right ? -DIAG_GUTTER : DIAG_GUTTER, y);
    return label;
}

void diagnostic_view_init(bool manual)
{
    static const char *const labels[] = {DIAG_LABELS_PROFILE, DIAG_LABELS_CLOCK, DIAG_LABELS_CA,
                                          DIAG_LABELS_CARRIER, DIAG_LABELS_ADDRESS};
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(DIAG_COLOR_BACKGROUND), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    line(DIAG_LABELS_TITLE, DIAG_HEADER_Y, DIAG_COLOR_TITLE, false, true);
    line("MIC OFF", DIAG_HEADER_Y + 4, DIAG_COLOR_ACCENT, true, false);
    for (int i = 0; i < CHECK_COUNT; ++i) {
        int y = DIAG_ROW_Y + i * DIAG_ROW_STEP;
        line(labels[i], y, DIAG_COLOR_TEXT, false, false);
        values[i] = line("-", y, DIAG_COLOR_TITLE, true, false);
    }
    line(DIAG_LABELS_SCOPE, DIAG_FOOTER_Y, DIAG_COLOR_NOTE, false, false);
    line(manual ? DIAG_LABELS_STATIC : DIAG_LABELS_DHCP, DIAG_FOOTER_Y, DIAG_COLOR_NOTE, true, false);
}

void diagnostic_view_update(const struct diagnostic_snapshot *state)
{
    for (int i = 0; i < CHECK_COUNT; ++i) {
        enum diagnostic s = state->result[i];
        uint32_t color = s == OK ? DIAG_COLOR_OK :
            (s == UNCHECKED || s == PROBING || s == WAIT_DHCP || s == NEED_TIME) ?
            DIAG_COLOR_WAIT : DIAG_COLOR_ERROR;
        lv_obj_set_style_text_color(values[i], lv_color_hex(color), 0);
        lv_label_set_text(values[i], diagnostic_name(s));
    }
}
