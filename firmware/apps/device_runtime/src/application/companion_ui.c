/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <string.h>
#include <stdio.h>
#include "companion_ui.h"
#include "disp_backend.h"
#include "dmi_face_lvgl.h"
#include "dmi_subtitles.h"
#include "lcd_style.h"
#include "hw.h"
#ifdef CONFIG_DMIS31_AUDIO_CHECK
#include "audio_check.h"
#endif

static dmi_face_view_t view;
static dmi_subtitles_t cc;
static atomic_t revision;
static struct avatar avatar;
static uint8_t options[IX_HELLO_BYTES];
static K_MUTEX_DEFINE(lock);

/* The audio callback publishes a bounded snapshot. No SD, SPI, LVGL,
 * allocation or network wait is permitted while holding this lock. */
static struct k_spinlock frame_lock;
static struct frame {
    unsigned state, pose, stamp, remaining, frames, ms;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    unsigned cue_stamp;
#endif
    uint16_t len;
    bool lesson, changed, sample;
} playback;
static uint8_t pending[DMI_VOICE_MAX], displayed[DMI_VOICE_MAX];

static lv_obj_t *notice;
static char message[256];
static bool changed;
static atomic_t caption_action;

void ui_caption(enum caption_action action)
{
    atomic_set(&caption_action, action);
}

void ui_notice(const char *text)
{
    k_mutex_lock(&lock, K_FOREVER);
    snprintf(message, sizeof message, "%s", text ? text : "");
    changed = true;
    k_mutex_unlock(&lock);
}

static void selected(lv_event_t *event)
{
    companion_button(lv_event_get_code(event) == LV_EVENT_LONG_PRESSED ? BTN_LONG : BTN_SHORT);
}
static int shown_revision = -1;
static int shown_state = -1;

static bool save_cc(uint8_t mode)
{
    return hw_sd_ready() && hw_file_save("CC.BIN", &mode, 1) == 0;
}

static bool valid_cc(const void *buf, size_t len)
{
    uint8_t mode = *(const uint8_t *)buf;
    return len == 1 && (mode & 0xc0) == 0x80 && (mode & 0x30) != 0x30;
}

static void touched(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_LONG_PRESSED) companion_lesson();
    else companion_button(BTN_SHORT);
}

#if defined(CONFIG_DMIS31_USB_CLOCK) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0
static unsigned boot_pixels;
static lv_display_flush_cb_t panel_flush;

unsigned ui_boot_pixels(void) { return boot_pixels; }

/* Count non-black pixels on the first post-enable RGB565 frame only.
 * Inspect the buffer before DMA takes ownership. Never retain pixels. */
static void measure_boot(lv_display_t *display, const lv_area_t *area, uint8_t *map)
{
    size_t count = lv_area_get_size(area);
    for (size_t i = 0; i < count; ++i) boot_pixels += (map[i*2] | map[i*2+1]) != 0;
    panel_flush(display, area, map);
}
#endif

int ui_init(const struct robot_profile *p)
{
    const struct disp_backend *panel = disp_backend();
    if (panel->probe() || !lv_display_get_default()) return -ENODEV;
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_scrollable(screen, false);
    dmi_face_attach(&view, screen);
    if (!view.pixels) return -ENOMEM;
    lv_obj_set_clickable(view.canvas, true);
    lv_obj_add_event_cb(view.canvas, touched, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(view.canvas, touched, LV_EVENT_LONG_PRESSED, NULL);
    uint8_t pref;
    if (hw_file_load("CC.BIN", &pref, 1, valid_cc) != 1) pref = p->subtitles;
    dmi_cc_attach(&cc, screen, pref, save_cc);
    dmi_cc_locale(&cc, p->language ? "en" : "vi");
    notice = lv_label_create(screen);
    lv_obj_set_size(notice, panel->width, panel->height);
    lv_obj_set_style_text_font(notice, dmi_cc_font(panel->height <= LCD_COMPACT_HEIGHT ? 0 : 2), 0);
    lv_obj_set_style_bg_color(notice, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(notice, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(notice, lv_color_white(), 0);
    lv_obj_set_style_text_align(notice, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(notice, panel->height <= LCD_COMPACT_HEIGHT ? 5 : (panel->height - 96) / 2, 0);
    lv_obj_set_clickable(notice, true);
    lv_obj_set_hidden(notice, true);
    lv_obj_add_event_cb(notice, selected, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(notice, selected, LV_EVENT_LONG_PRESSED, NULL);
    ui_avatar(&p->face, NULL);
    ui_sync();
    int rc = panel->on(80);
    if (!rc) {
        /* A dirty rectangle update cannot restore the initial frame if
         * the controller discarded pixels while its display was off. */
        lv_display_t *display = lv_display_get_default();
#if defined(CONFIG_DMIS31_USB_CLOCK) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0
        panel_flush = lv_display_get_flush_cb(display);
        boot_pixels = 0;
        if (panel_flush && lv_display_get_color_format(display) == LV_COLOR_FORMAT_RGB565_SWAPPED)
            lv_display_set_flush_cb(display, measure_boot);
#endif
        lv_obj_invalidate(screen);
        lv_refr_now(display);
#if defined(CONFIG_DMIS31_USB_CLOCK) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0
        if (panel_flush) lv_display_set_flush_cb(display, panel_flush);
#endif
    }
    return rc;
}

void ui_avatar(const struct avatar *a, const uint8_t *ix)
{
    k_mutex_lock(&lock, K_FOREVER);
    avatar = *a;
    if (ix) memcpy(options, ix, sizeof options);
    else memset(options, 0, sizeof options);
    atomic_inc(&revision);
    k_mutex_unlock(&lock);
}

void ui_state(dmi_face_state_t s, unsigned mood)
{
    static const enum led_effect led[DMI_FACE_COUNT] = {
        LED_IDLE, LED_LISTEN, LED_THINK, LED_SPEAK, LED_OOPS, LED_OOPS,
        LED_HAPPY, LED_SCAN, LED_OOPS, LED_OFF
    };
    hw_leds(led[s]);
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    playback.state = (mood << 8) | s;
    if (s != DMI_FACE_SPEAKING) {
        playback.pose = 0;
        playback.sample = false;
    }
    k_spin_unlock(&frame_lock, key);
}

void ui_pcm(const uint8_t *metadata, uint8_t level)
{
    unsigned pose = dmi_face_audio_pose(metadata, level);
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    playback.pose = pose;
    playback.sample = true;
    k_spin_unlock(&frame_lock, key);
}

void ui_speech(const struct speech_cue *cue, unsigned remaining,
               const uint8_t *metadata, uint8_t level, unsigned mood)
{
    unsigned pose = dmi_face_audio_pose(metadata, level);
    hw_leds(LED_SPEAK);
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    playback.state = (mood << 8) | DMI_FACE_SPEAKING;
    playback.pose = pose;
    playback.sample = true;
    playback.stamp = k_uptime_get_32();
    playback.remaining = remaining;
    if (remaining + 1 == cue->frames || !playback.len) {
        playback.frames = cue->frames;
        playback.ms = 0;
        playback.lesson = cue->lesson;
        playback.len = cue->len;
        playback.changed = true;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        playback.cue_stamp = playback.stamp;
#endif
        memcpy(pending, cue->text, cue->len);
    }
    k_spin_unlock(&frame_lock, key);
}

/* Local speech has a duration estimate. Remote speech always uses ui_speech. */
void ui_text(bool ai, const uint8_t *data, size_t n, unsigned ms, bool lesson)
{
    if (!ai || !n || n > sizeof pending) return;
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    playback.frames = 0;
    playback.len = n;
    playback.ms = ms;
    playback.lesson = lesson;
    playback.changed = true;
    memcpy(pending, data, n);
    k_spin_unlock(&frame_lock, key);
}

void ui_clear(void)
{
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    memset(pending, 0, playback.len);
    playback.len = playback.frames = playback.pose = 0;
    playback.sample = false;
    playback.changed = true;
    k_spin_unlock(&frame_lock, key);
}

static struct frame snapshot(void)
{
    k_spinlock_key_t key = k_spin_lock(&frame_lock);
    if (playback.frames) {
        unsigned limit = playback.remaining ? LCD_AUDIO_HOLD_MS : DMI_AUDIO_FRAME_MS;
        if (k_uptime_get_32() - playback.stamp >= limit) {
            /* A stalled stream must not leave the last vowel open. On
             * resume, republish the current cue from the next PCM block. */
            memset(pending, 0, playback.len);
            playback.frames = playback.len = 0;
            playback.pose &= 0xffu;
            playback.sample = playback.changed = true;
        }
    }
    struct frame result = playback;
    if (result.changed && result.len) memcpy(displayed, pending, result.len);
    playback.sample = playback.changed = false;
    k_spin_unlock(&frame_lock, key);
    return result;
}

/* Only this task calls LVGL. Keep the menu out of the conversation viewport. */
void ui_sync(void)
{
    int action = atomic_clear(&caption_action);
    if (action) {
        bool previous = cc.lesson;
        dmi_cc_lesson(&cc, action == LESSON_CC);
        ui_notice(dmi_cc_cycle(&cc, action == SIZE_CC));
        dmi_cc_lesson(&cc, previous);
    }
    k_mutex_lock(&lock, K_FOREVER);
    struct avatar a = avatar;
    uint8_t ix[IX_HELLO_BYTES];
    memcpy(ix, options, sizeof ix);
    int rev = atomic_get(&revision);
    if (changed) {
        lv_obj_set_hidden(notice, !message[0]);
        lv_label_set_text(notice, message);
        changed = false;
    }
    k_mutex_unlock(&lock);

    bool remote = ix[IX_OFFSET_VERSION] == IX_VERSION;
    if (shown_revision != rev) {
        cc.session_font = remote ? ix[IX_OFFSET_FONT] : 0;
        lv_obj_set_style_text_font(cc.line, dmi_cc_font(cc.session_font ? cc.session_font - 1 : cc.scale), 0);
        dmi_cc_clear(&cc);
    }
    struct frame frame = snapshot();
    int value = frame.state;
    dmi_face_state_t s = value & 255;
    if (frame.changed) {
        if (frame.len && (!remote || ix[IX_OFFSET_SUBTITLES] != IX_SPEAKER_OFF)) {
            dmi_cc_lesson(&cc, frame.lesson);
            /* dmi_cc_line clears the old caption before validating the next. */
            dmi_cc_line(&cc, true, displayed, frame.len, frame.ms);
        } else {
            dmi_cc_clear(&cc);
        }
        if (frame.len) memset(displayed, 0, frame.len);
    }
    if (frame.frames)
        dmi_cc_progress(&cc, frame.frames - frame.remaining - 1, frame.frames);
    if (shown_state != value || shown_revision != rev) {
        if (s != DMI_FACE_SPEAKING) dmi_cc_clear(&cc);
        dmi_face_tint(&view, a.tint);
        if (s == DMI_FACE_SPEAKING && frame.sample)
            dmi_face_begin(&view, s, value >> 8);
        else
            dmi_face_show(&view, s, value >> 8);
        view.quiet = a.mode == IX_MODE_QUIET_FACE;
        view.no_gaze = remote && !ix[IX_OFFSET_GAZE];
        view.tempo = ix[IX_OFFSET_TEMPO_TICKS] * IX_TICK_MS;
        view.behavior.hold = ix[IX_OFFSET_HOLD_TICKS] * IX_TICK_MS;
        view.behavior.blink = ix[IX_OFFSET_BLINK_TICKS] * IX_BLINK_UNIT_MS;
        view.behavior.duration = ix[IX_OFFSET_BLINK_DURATION] * IX_TICK_MS;
        view.style = a.style;
        shown_state = value;
        shown_revision = rev;
    }
    unsigned cue = frame.pose;
    unsigned id = cue & 255;
    if (s == DMI_FACE_IDLE || (a.mode == IX_MODE_FIXED_FACE && s <= DMI_FACE_SPEAKING)
        || (remote && !ix[IX_OFFSET_REACTION] && s == DMI_FACE_SPEAKING)) id = a.idle;
    if (remote && s == DMI_FACE_SPEAKING) {
        unsigned level = (cue >> 16) * ix[IX_OFFSET_GAIN] / IX_MOTION_GAIN_PERCENT;
        cue = (cue & 0xffffu) | ((level > 255 ? 255 : level) << 16);
    }
    if (s != DMI_FACE_SPEAKING || frame.sample) {
        if (id) dmi_face_lcd(&view, id, (cue >> 8) & 255, cue >> 16);
        else if (s == DMI_FACE_SPEAKING) dmi_face_level(&view, cue >> 16);
    }
    /* Make this snapshot due in the regular LVGL pass. Forcing a second
     * refresh after the timer handler also steps animations a second time. */
    bool speaking = s == DMI_FACE_SPEAKING && frame.sample && frame.frames;
    if (speaking) {
        lv_timer_t *refresh = lv_display_get_refr_timer(lv_display_get_default());
        if (refresh) lv_timer_ready(refresh);
    }
    lv_timer_handler();
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    static bool caption;
    bool visible = s == DMI_FACE_SPEAKING && !lv_obj_is_hidden(cc.line);
    if (speaking) {
        uint32_t now = k_uptime_get_32();
        check_audio_rendered(cue >> 16, id, visible && (!caption || frame.changed),
                             now - frame.stamp, now - frame.cue_stamp);
    }
    caption = visible;
#endif
}
