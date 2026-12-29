// Native rendering on ESP-IDF and Zephyr. Only the immutable atlas lives in flash.
#include "dmi_face_lvgl.h"
#include "lcd_atlas.h"
#include "lcd_style.h"
#include "interaction.g.h"
#include "dmi_subtitles.h"
#include "psram_alloc.h"
#include <string.h>

_Static_assert(LCD_FACE_COUNT == IX_COUNT && LCD_TINT_COUNT == IX_TINTS, "Regenerate lcd_atlas.h");

static unsigned expression(const dmi_face_view_t *v, dmi_pose_t p)
{
    static const uint8_t ids[DMI_FACE_COUNT] = {
        [DMI_FACE_IDLE] = IX_STATE_IDLE, [DMI_FACE_LISTENING] = IX_STATE_LISTENING, [DMI_FACE_THINKING] = IX_STATE_THINKING,
        [DMI_FACE_SPEAKING] = IX_STATE_SPEAKING, [DMI_FACE_OFFLINE] = IX_STATE_OFFLINE, [DMI_FACE_ERROR] = IX_STATE_ERROR,
        [DMI_FACE_HAPPY] = IX_STATE_HAPPY, [DMI_FACE_CURIOUS] = IX_STATE_CURIOUS, [DMI_FACE_CONFUSED] = IX_STATE_CONFUSED,
        [DMI_FACE_SLEEPING] = IX_STATE_SLEEPING
    };
    if (p.expression == DMI_FACE_SLEEPING) return IX_STATE_SLEEPING;
    if (v->id) return v->id;
    if (v->behavior.direction) return v->behavior.direction < 0 ? IX_GLANCE_0 : IX_GLANCE_1;
    if (p.expression == DMI_FACE_SPEAKING && v->behavior.mood == 3) return IX_STATE_SAD;
    return ids[p.expression];
}

/* A run can cross both a column boundary and a scan line. Only transfer
 * painted spans to the panel, including their previous positions on clear. */
static void include_run(lv_area_t *areas, unsigned count, int pos, int length)
{
    while (length > 0) {
        int x = pos % LCD_W, y = pos / LCD_W;
        int end = LCD_W;
        lv_area_t *area = areas;
        if (count == DMI_EYE_CELLS) {
            int col = x * DMI_EYE_COLS / LCD_W;
            end = ((col + 1) * LCD_W + DMI_EYE_COLS - 1) / DMI_EYE_COLS;
            area += (y * DMI_EYE_ROWS / LCD_H) * DMI_EYE_COLS + col;
        }
        int span = LV_MIN(length, end - x);
        area->x1 = LV_MIN(area->x1, x);
        area->x2 = LV_MAX(area->x2, x + span - 1);
        area->y1 = LV_MIN(area->y1, y);
        area->y2 = LV_MAX(area->y2, y);
        pos += span;
        length -= span;
    }
}

// Each generated sprite contains sparse non-black runs. Row shifts are bounded
// by the empty margin in the source canvas; clip vertically at either edge.
static void layer(uint16_t *pixels, uint32_t offset, int x, int y, uint8_t tint,
                  lv_area_t *bounds, unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        bounds[i] = (lv_area_t){LCD_W, LCD_H, -1, -1};
    const uint8_t *in = atlas + offset;
    int pos = LCD_W * y + x;
    for (;;) {
        pos += in[0] + ((int)in[1] << 8);
        unsigned n = in[2];
        if (!n) return;
        in += 3;
        const bool draw = pos >= 0 && (unsigned)pos + n <= LCD_W * LCD_H;
        if (draw) include_run(bounds, count, pos, (int)n);
        for (unsigned j = 0; j < n;) {
            unsigned repeat = 1;
            uint8_t index = *in++;
            if (!index) {
                repeat = *in++;
                index = *in++;
                if (!repeat || repeat > n - j) return;
            }
            if (draw) {
                uint16_t color = index < 32 ? tints[tint][index] : colors[index];
                for (unsigned i = 0; i < repeat; ++i) pixels[pos + (int)(j + i)] = color;
            }
            j += repeat;
        }
        pos += (int)n;
    }
}

/* Area sampling keeps thin lids, highlights and curved mouths visible on
 * the small panel. Each source pixel is read once per changed expression. */
static void reduce(const uint16_t *src, uint16_t *out, unsigned w, unsigned h)
{
    /* All atlas layers including the lowest accent and vertical motion
     * fit before row 196. Trim only the unpainted lower margin. */
    unsigned source_h = LCD_H - LCD_COMPACT_TRIM;
    for (unsigned y = 0; y < h; y++) {
        unsigned first = y * source_h / h, last = (y + 1) * source_h / h;
        for (unsigned x = 0; x < w; x++) {
            unsigned left = x * LCD_W / w, right = (x + 1) * LCD_W / w;
            unsigned r = 0, g = 0, b = 0;
            for (unsigned j = first; j < last; ++j) {
                for (unsigned i = left; i < right; ++i) {
                    uint16_t c = src[j * LCD_W + i];
                    r += c >> 11;
                    g += (c >> 5) & 63;
                    b += c & 31;
                }
            }
            unsigned n = (right - left) * (last - first);
            *out++ = ((r + n / 2) / n << 11) | ((g + n / 2) / n << 5) | ((b + n / 2) / n);
        }
    }
}

/* Refresh the old and new sprite positions together, including pixels
 * that have gone black. LVGL invalidation uses screen coordinates. */
static void refresh_sprite(lv_obj_t *canvas, lv_area_t old, lv_area_t next)
{
    lv_area_t a;
    lv_obj_get_coords(canvas, &a);
    lv_area_t dirty = {
        a.x1 + LV_MIN(old.x1, next.x1), a.y1 + LV_MIN(old.y1, next.y1),
        a.x1 + LV_MAX(old.x2, next.x2), a.y1 + LV_MAX(old.y2, next.y2)
    };
    if (dirty.x1 <= dirty.x2 && dirty.y1 <= dirty.y2)
        lv_obj_invalidate_area(canvas, &dirty);
}

/* Bounds come from clipped atlas runs. A jaw can overlap an accent,
 * so restore the eye layer on overlap even if its pose has not changed. */
static void clear_area(uint16_t *pixels, lv_area_t a)
{
    if (a.x1 > a.x2 || a.y1 > a.y2) return;
    for (int row = a.y1; row <= a.y2; ++row)
        memset(&pixels[row * LCD_W + a.x1], 0, (a.x2 - a.x1 + 1) * sizeof(*pixels));
}

static bool overlaps_eye(const dmi_face_view_t *v)
{
    lv_area_t a = v->mouth_area;
    for (unsigned i = 0; i < DMI_EYE_CELLS; ++i) {
        lv_area_t eye = v->eye_area[i];
        if (eye.x1 <= a.x2 && eye.x2 >= a.x1 && eye.y1 <= a.y2 && eye.y2 >= a.y1)
            return true;
    }
    return false;
}

static void render(dmi_face_view_t *v, uint32_t now)
{
    const dmi_behavior_t *b = &v->behavior;
    const dmi_pose_t p = dmi_behavior_pose(b, now);
    unsigned t = now - b->since;
    unsigned id = expression(v, p) - 1;
    static const unsigned interval[] = IX_TEMPOS;
    unsigned step = v->quiet ? 0 : (t / (v->tempo ? v->tempo : interval[v->style])) % 8;
    unsigned opening = step;
    if (!v->quiet && (b->state == DMI_FACE_IDLE || b->state == DMI_FACE_SPEAKING) &&
        p.expression != DMI_FACE_SLEEPING && p.eye_height < 65)
        opening = p.eye_height < 25 ? 9 : 8;
    int x = !v->quiet && !v->no_gaze && p.expression == DMI_FACE_IDLE ? p.gaze_x / 4 : 0;
    int y = v->quiet ? 0 : p.lift / 2;
    unsigned top = eyes[id][opening];
    unsigned bottom = mouth[id][step];
    if (b->state == DMI_FACE_SPEAKING) {
        unsigned jaw = now - b->last_audio < (b->hold ? b->hold : IX_MOTION_HOLD_MS) ? (b->level * 12 + 127) / 255 : 0;
        bottom = speech[jaw ? v->vowel : 0][jaw];
    }
    if (v->top == top && v->bottom == bottom && v->x == x && v->y == y) return;
    bool full = v->top == UINT32_MAX || v->image.header.w != LCD_W;
    bool eyes_changed = v->top != top || v->x != x || v->y != y;
    bool mouth_changed = v->bottom != bottom || v->x/2 != x/2 || v->y != y;
    lv_area_t eye_area[DMI_EYE_CELLS], mouth_area = v->mouth_area;
    if (eyes_changed) memcpy(eye_area, v->eye_area, sizeof eye_area);
    v->top = top;
    v->bottom = bottom;
    v->x = x;
    v->y = y;
    uint16_t *pixels = v->pixels;
    if (full) {
        memset(pixels, 0, LCD_W * LCD_H * sizeof(*pixels));
    } else {
        clear_area(pixels, mouth_area);
        if (eyes_changed) {
            for (unsigned i = 0; i < DMI_EYE_CELLS; ++i)
                clear_area(pixels, eye_area[i]);
        }
    }
    if (full || eyes_changed || overlaps_eye(v)) {
        layer(pixels, top, x, y, v->tint, v->eye_area, DMI_EYE_CELLS);
    }
    layer(pixels, bottom, x/2, y, v->tint, &v->mouth_area, 1);
    if (v->image.header.w != LCD_W) {
        reduce(pixels, pixels + LCD_W * LCD_H, v->image.header.w, v->image.header.h);
    }
    if (full) lv_obj_invalidate(v->canvas);
    else {
        if (eyes_changed) {
            for (unsigned i = 0; i < DMI_EYE_CELLS; ++i)
                refresh_sprite(v->canvas, eye_area[i], v->eye_area[i]);
        }
        if (mouth_changed) refresh_sprite(v->canvas, mouth_area, v->mouth_area);
    }
}

static void redraw(lv_timer_t *timer)
{
    render(lv_timer_get_user_data(timer), lv_tick_get());
}

static void on_delete(lv_event_t *event)
{
    dmi_face_view_t *v = lv_event_get_user_data(event);
    lv_timer_delete(v->timer);
    robot_psram_free(v->pixels);
    *v = (dmi_face_view_t){0};
}

void dmi_face_attach(dmi_face_view_t *v, lv_obj_t *parent)
{
    *v = (dmi_face_view_t){0};
    /* Reserve the largest font even when captions are disabled. Changing
     * settings, turns or speakers must never move the eyes. */
    lv_display_t *display = lv_obj_get_display(parent);
    int height = lv_display_get_vertical_resolution(display);
    bool small = height <= LCD_COMPACT_HEIGHT;
    int pad = height > LCD_CONTENT_HEIGHT ? (height - LCD_CONTENT_HEIGHT) / 2 : 0;
    int room = height - 2 * pad - lv_font_get_line_height(dmi_cc_font(2)) -
        (small ? LCD_COMPACT_BOTTOM + LCD_COMPACT_GAP : LCD_CAPTION_BOTTOM + LCD_FACE_GAP);
    if (room <= 0) return;
    unsigned w = LCD_W, h = LCD_H;
    if (lv_display_get_horizontal_resolution(display) < LCD_W || room < LCD_H) {
        unsigned source_h = LCD_H - LCD_COMPACT_TRIM;
        h = (unsigned)room < source_h ? (unsigned)room : source_h;
        w = h * LCD_W / source_h;
        unsigned limit = lv_display_get_horizontal_resolution(display);
        if (w > limit) {
            w = limit;
            h = w * source_h / LCD_W;
        }
        w &= ~1u;
        if (!w || !h) return;
    }
    unsigned extra = w == LCD_W ? 0 : w * h;
    v->pixels = robot_psram_malloc((LCD_W * LCD_H + extra) * sizeof(*v->pixels));
    if (!v->pixels) return;
    v->image = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = w, .h = h, .stride = w * 2},
        .data_size = w * h * 2,
        .data = (const uint8_t *)(v->pixels + (extra ? LCD_W * LCD_H : 0))
    };
    v->top = UINT32_MAX;
    /* Use the native image widget for the PSRAM-backed RGB565 descriptor,
     * as on the original panel. Update only the dirty sprite bounds. */
    v->canvas = lv_image_create(parent);
    lv_obj_remove_style_all(v->canvas);
    lv_image_set_src(v->canvas, &v->image);
    lv_obj_set_scrollable(v->canvas, false);
    lv_obj_set_size(v->canvas, w, h);
    /* In the full atlas, the neutral face spans rows 34..159. Center
     * that artwork, including the brows, when the caption still fits.
     * Keep the existing placement on shorter and scaled panels. */
    int top = pad + (room - (int)h) / 2;
    int centered = height / 2 - (34 + 159 + 1) / 2;
    if (h == LCD_H && centered >= pad && centered + (int)h <= pad + room)
        top = centered;
    lv_obj_align(v->canvas, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_add_event_cb(v->canvas, on_delete, LV_EVENT_DELETE, v);
    v->timer = lv_timer_create(redraw, DMI_FACE_TICK_MS, v);
    dmi_face_show(v, DMI_FACE_IDLE, 0);
}

void dmi_face_begin(dmi_face_view_t *v, dmi_face_state_t state, unsigned mood)
{
    v->id = 0;
    v->vowel = 1;
    dmi_behavior_enter(&v->behavior, state, mood, lv_tick_get());
}

void dmi_face_show(dmi_face_view_t *v, dmi_face_state_t state, unsigned mood)
{
    dmi_face_begin(v, state, mood);
    if (v->pixels) render(v, v->behavior.since);
}

static void render_audio(dmi_face_view_t *v, uint8_t level)
{
    uint32_t now = lv_tick_get();
    dmi_behavior_audio(&v->behavior, level, now);
    /* An audio-driven frame replaces this tick, never the next idle tick. */
    if (v->timer) lv_timer_reset(v->timer);
    if (v->pixels) render(v, now);
}

void dmi_face_level(dmi_face_view_t *v, uint8_t level)
{
    v->id = 0;
    v->vowel = 1;
    render_audio(v, level);
}

void dmi_face_tint(dmi_face_view_t *v, uint8_t tint)
{
    if (tint >= LCD_TINT_COUNT || tint == v->tint) return;
    v->tint = tint;
    v->top = UINT32_MAX;
    if (v->pixels) render(v, lv_tick_get());
}

void dmi_face_lcd(dmi_face_view_t *v, uint8_t id, uint8_t vowel, uint8_t level)
{
    if (!id || id > LCD_FACE_COUNT || vowel >= 6) return;
    v->id = id;
    v->vowel = vowel;
    if (v->behavior.state == DMI_FACE_SPEAKING) {
        render_audio(v, level);
    }
}
