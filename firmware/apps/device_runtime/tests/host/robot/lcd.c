/* SPDX-License-Identifier: Apache-2.0 */
/* Use real LVGL glyph metrics and the firmware atlas on a memory display. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dmi_face_lvgl.h"
#include "dmi_subtitles.h"
#include "lcd_style.h"
#include "interaction.g.h"
#include "psram_alloc.h"

void *robot_psram_malloc(size_t n) { return malloc(n); }
void robot_psram_free(void *p) { free(p); }
static int width, height, flushed;
static unsigned sent_pixels;
static uint16_t buffer[480 * 320];
static uint16_t band_a[480 * 16], band_b[480 * 16];
static bool partial;
static lv_display_t *panel;
static lv_obj_t *root;
static dmi_face_view_t face;
static dmi_subtitles_t cc;
static uint8_t saved;

static bool save(uint8_t pref) { saved = pref; return true; }

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *pixels)
{
    assert(area->x1 >= 0 && area->y1 >= 0 && area->x2 < width && area->y2 < height);
    sent_pixels += lv_area_get_size(area);
    if (partial) {
        /* ST7796S consumes RGB565 high byte first, one dirty band at a time. */
        const uint8_t *src = pixels;
        for (int y = area->y1; y <= area->y2; ++y) {
            for (int x = area->x1; x <= area->x2; ++x) {
                buffer[y * width + x] = (uint16_t)src[0] << 8 | src[1];
                src += 2;
            }
        }
    }
    flushed++;
    lv_display_flush_ready(d);
}

static void draw(unsigned ms)
{
    lv_tick_inc(ms);
    lv_timer_handler();
    lv_refr_now(panel);
}

static void check_line(void)
{
    lv_obj_update_layout(root);
    assert(!lv_obj_is_hidden(cc.line));
    assert(lv_obj_get_child_count(root) == 2);
    assert(lv_obj_get_y(face.canvas) + lv_obj_get_height(face.canvas) <= lv_obj_get_y(cc.line));
    assert(lv_obj_get_y(cc.line) + lv_obj_get_height(cc.line) <= height);
    assert(lv_obj_get_height(cc.line) == lv_font_get_line_height(dmi_cc_font(cc.scale)));
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(cc.line), dmi_cc_font(cc.scale),
                     0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    assert(size.x <= cc.width);
}

static void line(const char *s)
{
    dmi_cc_line(&cc, true, (const uint8_t *)s, strlen(s), 0);
}

/* Compare the retained panel with a fresh reconstruction at the same audio
 * tick, even when a new mouth has uncovered an accent from the eye layer. */
static void verify_speech_damage(void)
{
    if (!partial) return;
    const size_t bytes = (size_t)width * height * sizeof(*buffer);
    uint16_t *saved_frame = malloc(bytes);
    assert(saved_frame);
    unsigned peak_pose = 0, peak_jaw = 0, frames = 0;
    for (unsigned id = 1; id <= IX_COUNT; ++id) {
        dmi_face_begin(&face, DMI_FACE_SPEAKING, 0);
        for (unsigned step = 0; step < 13; ++step) {
            sent_pixels = 0;
            if (!step) line(id % 2 ? "OK" : "A longer caption.");
            unsigned vowel = step % 6;
            uint8_t level = step * 255 / 12;
            dmi_face_lcd(&face, id, vowel, level);
            lv_refr_now(panel);
            check_line();
            assert(lv_obj_get_width(cc.line) <= cc.width);
            int gap = width - lv_obj_get_width(cc.line) - 2 * lv_obj_get_x(cc.line);
            assert(abs(gap) <= 1);
            if (step) peak_jaw = LV_MAX(peak_jaw, sent_pixels);
            else peak_pose = LV_MAX(peak_pose, sent_pixels);
            memcpy(saved_frame, buffer, bytes);
            face.top = UINT32_MAX;
            dmi_face_lcd(&face, id, vowel, level);
            lv_obj_invalidate(root);
            lv_refr_now(panel);
            assert(!memcmp(saved_frame, buffer, bytes));
            ++frames;
        }
    }
    assert(peak_jaw && peak_jaw < peak_pose && peak_pose < (unsigned)(width * height));
    printf("Matched %u speech frames, peak pose %u px, peak jaw %u px\n",
           frames, peak_pose, peak_jaw);
    free(saved_frame);
}

static void pages(const char *text)
{
    char recovered[DMI_CC_MAX + 1] = {0};
    unsigned last = 0;
    line(text);
    for (unsigned f = 0; f < 250; f++) {
        dmi_cc_progress(&cc, f, 250);
        if (cc.next == last) continue;
        last = cc.next;
        check_line();
        const char *page = lv_label_get_text(cc.line);
        assert(*page && strlen(recovered) + strlen(page) <= strlen(text));
        if (text[strlen(recovered)] == ' ') strcat(recovered, " ");
        strcat(recovered, page);
    }
    assert(!strcmp(recovered, text));
    dmi_cc_progress(&cc, 250, 250);
    assert(lv_obj_is_hidden(cc.line) && !cc.length);
}

static void verify_captions(void)
{
    for (unsigned size = 0; size < 3; ++size) {
        pages("Hôm nay mình cùng đi tìm hiểu vì sao bầu trời có màu xanh nhé!");
        pages("You can ask another question when the robot finishes speaking.");
        pages("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
        dmi_cc_cycle(&cc, true);
    }
    dmi_cc_cycle(&cc, false);
    assert(!(saved & DMI_CC_AI));
    line("off");
    assert(lv_obj_is_hidden(cc.line) && !cc.length);
    dmi_cc_lesson(&cc, true);
    dmi_cc_line(&cc, true, (const uint8_t *)"Hello", 5, 800);
    check_line();
    draw(820 + LCD_REFRESH_MS);
    assert(lv_obj_is_hidden(cc.line));
    dmi_cc_lesson(&cc, false);
    dmi_cc_cycle(&cc, false);
    assert((saved & 15) == 5);
    line("Xin\nchào!");
    assert(!strcmp(lv_label_get_text(cc.line), "Xin chào!"));
    dmi_cc_line(&cc, false, (const uint8_t *)"private", 7, 0);
    assert(!strcmp(lv_label_get_text(cc.line), "Xin chào!"));
    dmi_cc_clear(&cc);
    dmi_cc_line(&cc, true, (const uint8_t *)"\xe0\x80", 2, 0);
    assert(lv_obj_is_hidden(cc.line) && !cc.length);
    dmi_cc_line(&cc, true, (const uint8_t *)"X", DMI_CC_MAX + 1, 0);
    assert(lv_obj_is_hidden(cc.line));
    dmi_face_show(&face, DMI_FACE_SPEAKING, 0);
    dmi_face_lcd(&face, 21, 2, 255);
    draw(40);
    uint32_t open = face.bottom;
    draw(LCD_AUDIO_HOLD_MS + 40);
    assert(open != face.bottom);
    dmi_face_level(&face, 170);
    assert(!face.id && face.vowel == 1);
    dmi_face_show(&face, DMI_FACE_LISTENING, 0);
    assert(!face.behavior.level && !cc.length);
}

/* CPU test input contains synthetic robot output only. Each cue has two
 * big-endian counts (frames, UTF-8 bytes), then text and its audio frames.
 * An audio frame is mood, 320 native PCM samples and 29 bytes of pose data
 * (zeroes when absent). Never write the audio or text to the test log. */
static void replay(void)
{
    unsigned total = 0, pages = 0, cues = 0, changes = 0;
    uint32_t mouth = 0;
    int mood = -1;
    uint8_t header[4], text[DMI_CC_MAX], pose[29];
    int16_t pcm[320];
    size_t n;
    while ((n = fread(header, 1, sizeof header, stdin))) {
        assert(n == sizeof header);
        unsigned frames = header[0] * 256 + header[1];
        unsigned len = header[2] * 256 + header[3];
        assert(frames && len && len <= sizeof text);
        assert(fread(text, 1, len, stdin) == len);
        unsigned shown = 0;
        ++cues;
        for (unsigned f = 0; f < frames; f++) {
            int next = fgetc(stdin);
            assert(next >= 0 && next <= 3);
            assert(fread(pcm, 1, sizeof pcm, stdin) == sizeof pcm);
            assert(fread(pose, 1, sizeof pose, stdin) == sizeof pose);
            if (mood != next) {
                mood = next;
                dmi_face_show(&face, DMI_FACE_SPEAKING, mood);
            }
            if (!f) dmi_cc_line(&cc, true, text, len, 0);
            dmi_cc_progress(&cc, f, frames);
            unsigned level = dmi_face_pcm_level(pcm, 320, 1);
            if (pose[0]) {
                unsigned cue = dmi_face_audio_pose(pose, level);
                dmi_face_lcd(&face, cue & 255, (cue >> 8) & 255, level);
            } else {
                dmi_face_level(&face, level);
            }
            draw(20);
            check_line();
            if (mouth != face.bottom) { ++changes; mouth = face.bottom; }
            if (shown != cc.next) { ++pages; shown = cc.next; }
            ++total;
        }
        assert(shown == cc.length);
    }
    assert(feof(stdin) && !ferror(stdin) && total && changes > 1);
    dmi_cc_clear(&cc);
    dmi_face_show(&face, DMI_FACE_LISTENING, 0);
    draw(40);
    assert(lv_obj_is_hidden(cc.line) && !face.behavior.level);
    printf("OK %d x %d: %u frames, %u mouth changes, %u cues, %u pages\n",
           width, height, total, changes, cues, pages);
}

int main(int argc, char **argv)
{
    bool playback = argc == 4 && !strcmp(argv[3], "--replay");
    partial = argc == 4 && !strcmp(argv[3], "--panel");
    assert(argc == 3 || playback || partial);
    width = atoi(argv[1]);
    height = atoi(argv[2]);
    assert(width > 0 && width <= 480 && height > 0 && height <= 320);
    lv_init();
    panel = lv_display_create(width, height);
    if (partial) {
        lv_display_set_color_format(panel, LV_COLOR_FORMAT_RGB565_SWAPPED);
        lv_display_set_buffers(panel, band_a, band_b, sizeof band_a, LV_DISPLAY_RENDER_MODE_PARTIAL);
    } else {
        lv_display_set_color_format(panel, LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers(panel, buffer, NULL, width * height * 2, LV_DISPLAY_RENDER_MODE_FULL);
    }
    lv_display_set_flush_cb(panel, flush);
    root = lv_screen_active();
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    dmi_face_attach(&face, root);
    assert(face.pixels);
    if (partial) {
        lv_obj_invalidate(root);
        lv_refr_now(panel);
        unsigned lit = 0;
        for (int p = 0; p < width * height; ++p) lit += buffer[p] != 0;
        assert(lit && flushed > 1);
        printf("Initial frame: %u non-black pixels in %d bands\n", lit, flushed);
    }
    if (playback) {
        dmi_cc_attach(&cc, root, 0, save);
        replay();
        lv_deinit();
        return 0;
    }
    /* Previously stored OFF and user-only chat modes must remain private. */
    for (int config = 0x9c; config <= 0x9e; config += 2) {
        dmi_cc_attach(&cc, root, config, save);
        line("hidden");
        assert(!cc.length && lv_obj_is_hidden(cc.line));
        dmi_cc_lesson(&cc, true);
        line("lesson");
        check_line();
        lv_obj_delete(cc.line);
    }
    dmi_cc_attach(&cc, root, 0x9f, save);
    dmi_cc_line(&cc, false, (const uint8_t *)"private", 7, 0);
    assert(lv_obj_is_hidden(cc.line) && !cc.length);
    line("Xin chào!");
    assert(!strcmp(lv_label_get_text(cc.line), "Xin chào!"));
    check_line();

    FILE *gallery = fopen("poses.rgb565", "wb");
    assert(gallery);
    /* Host memory only. Compare the face area, never the subtitle text. */
    const size_t stride = (size_t)width * height;
    uint16_t *rendered = calloc(IX_COUNT * stride, sizeof(*rendered));
    assert(rendered);
    for (int tint = 0; tint < IX_TINTS; tint++) {
        dmi_face_tint(&face, tint);
        for (int i = 1; i <= IX_COUNT; ++i) {
            dmi_face_show(&face, DMI_FACE_IDLE, 0);
            dmi_face_lcd(&face, i, 1, 0);
            draw(40);
            const int rows = lv_obj_get_y(cc.line);
            assert(rows > 0 && rows <= height);
            unsigned lit = 0;
            for (int p = 0; p < width * rows; ++p) lit += buffer[p] != 0;
            assert(lit && flushed);
            if (i == 1 && width == 480 && height == 320 && LCD_CONTENT_HEIGHT == 320) {
                int left = width, right = 0, top = rows, bottom = 0;
                for (int p = 0; p < width * rows; ++p) {
                    if (!buffer[p]) continue;
                    int x = p % width, y = p / width;
                    if (x < left) left = x;
                    if (x > right) right = x;
                    if (y < top) top = y;
                    if (y > bottom) bottom = y;
                }
                assert(abs(left + right + 1 - width) <= 1);
                assert(abs(top + bottom + 1 - height) <= 1);
            }
            const size_t bytes = (size_t)rows * width * sizeof(*rendered);
            for (int prior = 0; prior < i - 1; ++prior) {
                if (!memcmp(rendered + prior * stride, buffer, bytes)) {
                    fprintf(stderr, "duplicate faces %d and %d, tint %d\n", prior + 1, i, tint);
                    abort();
                }
            }
            memcpy(rendered + (i - 1) * stride, buffer, bytes);
            if (!tint) {
                assert(fwrite(buffer, 2, width * height, gallery) == width * height);
                if (i == 1) {
                    FILE *fp = fopen("preview.ppm", "wb");
                    assert(fp);
                    fprintf(fp, "P6\n%d %d\n255\n", width, height);
                    for (int p = 0; p < width * height; p++) {
                        uint16_t c = buffer[p];
                        fputc((c >> 11) * 255 / 31, fp);
                        fputc((c >> 5 & 63) * 255 / 63, fp);
                        fputc((c & 31) * 255 / 31, fp);
                    }
                    fclose(fp);
                }
            }
        }
    }
    free(rendered);
    assert(fclose(gallery) == 0);
    verify_speech_damage();
    verify_captions();
    printf("OK %d x %d, %d unique poses x %d tints, 3 sizes, robot only, audio cursor and silence\n",
           width, height, IX_COUNT, IX_TINTS);
    lv_deinit();
}
