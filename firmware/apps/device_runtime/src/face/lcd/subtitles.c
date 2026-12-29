/* SPDX-License-Identifier: Apache-2.0 */
#include "dmi_subtitles.h"
#include "subtitle_fonts.h"
#include "captions.g.h"
#include "lcd_style.h"
#include <string.h>

static const lv_font_t *const fonts[] = {&may_14, &may_16, &may_19};

const lv_font_t *dmi_cc_font(unsigned scale)
{
    return fonts[scale < 3 ? scale : LCD_DEFAULT_SCALE];
}

void dmi_cc_clear(dmi_subtitles_t *cc)
{
    cc->duration = cc->next = cc->page_end = cc->glyphs = 0;
    if (cc->length) {
        memset(cc->text, 0, cc->length);
        lv_label_set_text(cc->line, "");
    }
    cc->length = 0;
    lv_obj_set_hidden(cc->line, true);
}

const char *dmi_cc_cycle(dmi_subtitles_t *cc, bool size)
{
    dmi_cc_clear(cc);
    if (size) {
        cc->session_font = 0;
        cc->scale = (cc->scale + 1) % 3;
        lv_obj_set_style_text_font(cc->line, fonts[cc->scale], 0);
    } else {
        cc->pref[cc->lesson] ^= DMI_CC_AI;
    }
    uint8_t config = 0x80 | cc->pref[0] | (cc->pref[1] << 2) | (cc->scale << 4);
    cc->unsaved = !cc->save || !cc->save(config);
    const dmi_cc_copy_t *labels = &caption_labels[cc->locale];
    return cc->unsaved ? labels->unsaved : size ? labels->sizes[cc->scale] :
           labels->modes[cc->pref[cc->lesson]];
}

void dmi_cc_locale(dmi_subtitles_t *cc, const char *locale)
{
    cc->locale = locale && !strcmp(locale, "en") ? 1 : 0;
}

void dmi_cc_lesson(dmi_subtitles_t *cc, bool lesson)
{
    if (cc->lesson != lesson) dmi_cc_clear(cc);
    cc->lesson = lesson;
}

/* The atlas fonts have no kerning. Measure complete UTF-8 glyphs, wrapping
 * only at words unless a single word itself is wider than the panel. */
static uint32_t glyph(const char *s, unsigned *i)
{
    uint8_t c = s[(*i)++];
    if (c < 128) return c;
    unsigned extra = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    uint32_t value = c & (0x3f >> extra);
    while (extra--) value = (value << 6) | (s[(*i)++] & 63);
    return value;
}

static void next_page(dmi_subtitles_t *cc)
{
    unsigned first = cc->next, at = first, width = 0, space = first;
    unsigned count = 0, before = 0;
    while (at < cc->length) {
        unsigned prev = at;
        uint32_t c = glyph(cc->text, &at);
        if (c == ' ') { space = prev; before = count; }
        width += lv_font_get_glyph_width(fonts[cc->session_font ? cc->session_font - 1 : cc->scale], c, 0);
        if (width > cc->width && prev > first) {
            at = space > first ? space : prev;
            if (space > first) count = before;
            break;
        }
        ++count;
    }
    char end = cc->text[at];
    cc->text[at] = '\0';
    lv_label_set_text(cc->line, cc->text + first);
    cc->text[at] = end;
    cc->next = at + (end == ' ');
    cc->page_end += count + (end == ' ');
    lv_obj_set_hidden(cc->line, false);
}

void dmi_cc_progress(dmi_subtitles_t *cc, unsigned elapsed, unsigned total)
{
    if (!total || elapsed >= total) {
        dmi_cc_clear(cc);
        return;
    }
    unsigned position = (uint64_t)cc->glyphs * elapsed / total;
    while (cc->next < cc->length && position >= cc->page_end) next_page(cc);
}

void dmi_cc_line(dmi_subtitles_t *cc, bool ai, const uint8_t *text, size_t len, uint32_t ms)
{
    if (!ai) return;
    dmi_cc_clear(cc);
    if (!cc->pref[cc->lesson] || !text || !len || len > DMI_CC_MAX) return;
    /* Flatten line breaks. Verify each boundary before measuring a glyph. */
    for (unsigned i = 0; i < len;) {
        uint8_t c = text[i];
        unsigned n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (!c || (c >= 0x80 && c < 0xc2) || c > 0xf4 || i + n > len) goto bad;
        for (unsigned j = 1; j < n; j++)
            if ((text[i+j] & 0xc0) != 0x80) goto bad;
        if ((c == 0xe0 && text[i+1] < 0xa0) || (c == 0xed && text[i+1] >= 0xa0) ||
            (c == 0xf0 && text[i+1] < 0x90) || (c == 0xf4 && text[i+1] >= 0x90)) goto bad;
        if (c <= ' ') {
            ++i;
            if (!cc->length || cc->text[cc->length - 1] == ' ') continue;
            cc->text[cc->length++] = ' ';
        } else {
            memcpy(cc->text + cc->length, text + i, n);
            cc->length += n;
            i += n;
        }
        ++cc->glyphs;
    }
    if (cc->length && cc->text[cc->length - 1] == ' ') {
        --cc->length;
        --cc->glyphs;
    }
    cc->text[cc->length] = 0;
    cc->start = lv_tick_get();
    cc->duration = ms;
    if (cc->length) next_page(cc);
    return;
bad:
    dmi_cc_clear(cc);
}

static void tick(lv_timer_t *timer)
{
    dmi_subtitles_t *cc = lv_timer_get_user_data(timer);
    if (cc->duration) dmi_cc_progress(cc, lv_tick_elaps(cc->start), cc->duration);
}

static void detach(lv_event_t *event)
{
    lv_timer_delete(lv_event_get_user_data(event));
}

void dmi_cc_attach(dmi_subtitles_t *cc, lv_obj_t *screen, uint8_t config, dmi_cc_save_t save)
{
    *cc = (dmi_subtitles_t){.pref = {DMI_CC_AI, DMI_CC_AI}, .scale = LCD_DEFAULT_SCALE, .save = save};
    lv_display_t *display = lv_obj_get_display(screen);
    int height = lv_display_get_vertical_resolution(display);
    bool small = height <= LCD_COMPACT_HEIGHT;
    int pad = height > LCD_CONTENT_HEIGHT ? (height - LCD_CONTENT_HEIGHT) / 2 : 0;
    cc->width = lv_display_get_horizontal_resolution(display) -
                2 * (small ? LCD_COMPACT_GUTTER : LCD_CAPTION_GUTTER);
    if ((config & 0xc0) == 0x80 && ((config >> 4) & 3) < 3) {
        /* Preserve explicit opt-out. Never display or retain user speech. */
        cc->pref[0] = config & DMI_CC_AI;
        cc->pref[1] = (config >> 2) & DMI_CC_AI;
        cc->scale = (config >> 4) & 3;
    }
    cc->line = lv_label_create(screen);
    lv_obj_remove_style_all(cc->line);
    /* The page is already measured. Keep short cues centered without
     * sending an entire panel-width stripe on every text change. */
    lv_obj_set_size(cc->line, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(cc->line, cc->width, 0);
    lv_obj_align(cc->line, LV_ALIGN_BOTTOM_MID, 0, -pad - (small ? LCD_COMPACT_BOTTOM : LCD_CAPTION_BOTTOM));
    lv_obj_set_style_text_font(cc->line, fonts[cc->scale], 0);
    lv_obj_set_style_text_align(cc->line, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(cc->line, lv_color_hex(LCD_INK), 0);
    lv_obj_set_style_text_letter_space(cc->line, 0, 0);
    lv_label_set_long_mode(cc->line, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_text(cc->line, "");
    dmi_cc_clear(cc);
    lv_obj_add_event_cb(cc->line, detach, LV_EVENT_DELETE, lv_timer_create(tick, LCD_REFRESH_MS, cc));
}
