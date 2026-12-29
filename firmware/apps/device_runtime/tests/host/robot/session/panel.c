/* SPDX-License-Identifier: Apache-2.0 */
/* Native LCD observer. The direct and SPI paths both discard pixels
 * until the backlight is enabled. No repaint is requested by the observer. */
#include <zephyr/drivers/display.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "disp_backend.h"
#include "psram_alloc.h"
#include "panel.h"

#define LCD DT_CHOSEN(zephyr_display)
enum { W = DT_PROP(LCD, width), H = DT_PROP(LCD, height) };
static uint16_t image[H][W];
static bool enabled, black_panel, has_ink, has_full;
static unsigned dark_pixels, first_face_ms, first_full_ms;
static unsigned ink(int x0, int x1, int y0, int y1);
static unsigned updates, covered;
static uint8_t seen[DIV_ROUND_UP(W * H, 8)];
static int label_y;
static const char *caption;
static FILE *trace;

static int write_pixels(uint16_t x, uint16_t y,
                        const struct display_buffer_descriptor *desc, const void *pixels)
{
    REQUIRE(desc->width && desc->height && desc->width <= desc->pitch);
    REQUIRE(x + desc->width <= W && y + desc->height <= H);
    REQUIRE(((desc->height - 1) * desc->pitch + desc->width) * 2 <= desc->buf_size);
    /* Charge payload time even for transfers begun before the backlight.
     * An in-flight dark band must not count toward the new visible frame. */
    bool visible = enabled && !black_panel;
    uint32_t pixels_sent = (uint32_t)desc->width * desc->height;
    if (!enabled) dark_pixels += pixels_sent;
    if (getenv("S31_TIMED")) {
        uint64_t bits = (uint64_t)pixels_sent * 16;
        k_usleep(DIV_ROUND_UP(bits * USEC_PER_SEC, PANEL_HZ));
    }
    if (!visible) return 0;
    const uint16_t *src = pixels;
    for (int row = 0; row < desc->height; ++row)
        memcpy(image[y + row] + x, src + row * desc->pitch, desc->width * 2);
    /* Count distinct pixels. A repeated band cannot hide a missing band. */
    if (covered < W * H) {
        for (unsigned row = y; row < y + desc->height; ++row) {
            for (unsigned col = x; col < x + desc->width; ++col) {
                unsigned pos = row * W + col;
                uint8_t mask = BIT(pos % 8);
                if (!(seen[pos / 8] & mask)) ++covered;
                seen[pos / 8] |= mask;
            }
        }
    }
    if (!has_ink && ink(0, W / 2, 0, H) && ink(W / 2, W, 0, H)) {
        has_ink = true;
        first_face_ms = k_uptime_get_32();
    }
    if (!has_full && covered == W * H) {
        has_full = true;
        first_full_ms = k_uptime_get_32();
    }
    if (!desc->frame_incomplete) ++updates;
    return 0;
}

#ifdef CONFIG_ST7796S
/* SPI carries address windows and bytes, without LVGL frame boundaries. */
void panel_window(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                  const uint8_t *bytes, size_t size)
{
    const struct display_buffer_descriptor band = {
        .width = width, .height = height, .pitch = width, .buf_size = size,
    };
    REQUIRE(write_pixels(x, y, &band, bytes) == 0);
}
#else
static int memory_write(const struct device *dev, uint16_t x, uint16_t y,
                        const struct display_buffer_descriptor *desc, const void *pixels)
{
    return write_pixels(x, y, desc, pixels);
}

static int on(const struct device *dev)
{
    panel_light();
    return 0;
}

static void caps(const struct device *dev, struct display_capabilities *out)
{
    static const pixel_format_t formats[] = {PIXEL_FORMAT_RGB_565X, 0};
    *out = (struct display_capabilities){
        .x_resolution = W, .y_resolution = H, .current_pixel_format = PIXEL_FORMAT_RGB_565X,
        .supported_pixel_formats = formats
    };
}

static DEVICE_API(display, api) = {
    .write = memory_write, .blanking_off = on, .get_capabilities = caps
};
DEVICE_DT_DEFINE(LCD, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, &api);

static int probe(void)
{
    return device_is_ready(DEVICE_DT_GET(LCD)) ? 0 : -ENODEV;
}

#endif

/* Inspect label semantics only on the thread that owns LVGL. Pixel checks
 * below are independent of widget visibility, so a failed flush is detected. */
static void inspect(lv_timer_t *timer)
{
    lv_obj_t *line = lv_timer_get_user_data(timer);
    if (!lv_obj_is_hidden(line)) {
        const char *text = lv_label_get_text(line);
        REQUIRE(caption && *text);
        if (trace) {
            static char last[512];
            if (strcmp(text, last)) {
                REQUIRE(strlen(text) < sizeof last);
                fprintf(trace, "%u %s\n", k_uptime_get_32(), text);
                strcpy(last, text);
            }
        } else REQUIRE(!strcmp(text, caption));
        REQUIRE(lv_obj_get_y(line) + lv_obj_get_height(line) <= H);
        label_y = lv_obj_get_y(line);
    }
}

void panel_light(void)
{
    REQUIRE(!enabled);
    enabled = true;
    black_panel = getenv("S31_DROP_PIXELS") != NULL;
    lv_obj_t *line = lv_obj_get_child(lv_screen_active(), 1);
    REQUIRE(lv_obj_check_type(line, &lv_label_class));
    if (getenv("S31_STREAM")) {
        trace = fopen("labels.txt", "w");
        REQUIRE(trace);
    }
    label_y = H;
    lv_timer_create(inspect, 10, line);
}

#ifndef CONFIG_ST7796S
static int enable(int brightness)
{
    REQUIRE(brightness > 0);
    return display_blanking_off(DEVICE_DT_GET(LCD));
}

const struct disp_backend *disp_backend(void)
{
    static const struct disp_backend backend = {
        .name = "Memory RGB565X", .width = W, .height = H, .probe = probe, .on = enable
    };
    return &backend;
}

#endif

void *robot_psram_malloc(size_t n) { return malloc(n); }
void robot_psram_free(void *p) { free(p); }

void panel_caption(const char *expected) { caption = expected; }
unsigned panel_updates(void) { return updates; }

static unsigned ink(int x0, int x1, int y0, int y1)
{
    unsigned count = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) count += image[y][x] != 0;
    return count;
}

unsigned panel_mouth_ink(void)
{
    /* Central lower face only. Exclude blinks and the subtitle lane. */
    return ink(W / 3, 2 * W / 3, 5 * H / 8, 4 * H / 5);
}

bool panel_has_text(void)
{
    return ink(0, W, label_y, H) != 0;
}

void panel_boot(void)
{
    unsigned tone_ms = k_uptime_get_32();
    /* The last band can still be owned by the Zephyr flush task.
     * Observe it without asking the UI to repaint. */
    for (unsigned i = 0; i < 10 && covered < W * H; ++i) k_msleep(1);
    unsigned left = ink(0, W / 2, 0, H);
    unsigned right = ink(W / 2, W, 0, H);
    printk("BOOT %ux%u enabled=%d coverage=%u left=%u right=%u\n",
           W, H, enabled, covered, left, right);
    printk("REDRAW dark_pixels=%u first_ink_ms=%u full_ms=%u tone_ms=%u\n",
           dark_pixels, first_face_ms, first_full_ms, tone_ms);
    REQUIRE(enabled && covered == W * H && left && right);
    panel_snapshot("idle");
}

void panel_snapshot(const char *name)
{
    REQUIRE(ink(0, W, 0, label_y) > 0);
    if (!getenv("S31_EXPORT")) return;
    char path[48];
    snprintf(path, sizeof path, "%s.rgb565be", name);
    FILE *file = fopen(path, "wb");
    REQUIRE(file && fwrite(image, sizeof image, 1, file) == 1 && !fclose(file));
}

/* Export the actual panel memory on a virtual clock. The independent
 * observer never drives LVGL or requests an extra render. */
static void record(void *a, void *b, void *c)
{
    if (!getenv("S31_STREAM")) return;
    FILE *out = fopen("video.rgb565be", "wb");
    REQUIRE(out);
    for (uint32_t at = 0;; at += 40) {
        k_sleep(K_TIMEOUT_ABS_MS(at));
        REQUIRE(fwrite(image, sizeof image, 1, out) == 1);
    }
}
K_THREAD_DEFINE(record_id, 8192, record, NULL, NULL, NULL, 13, 0, 0);
