/* SPDX-License-Identifier: Apache-2.0 */
/* Run the production diagnostic labels and layout on a memory display. */
#include <assert.h>
#include <stdio.h>
#include <lvgl.h>
#include "diagnostic_view.h"

enum { WIDTH = 480, HEIGHT = 320 };
static uint16_t buffer[WIDTH * HEIGHT];
static int frames;

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *rgb)
{
    assert(area->x1 == 0 && area->x2 == WIDTH - 1);
    assert(area->y1 == 0 && area->y2 == HEIGHT - 1);
    assert(rgb == (uint8_t *)buffer);
    frames++;
    lv_display_flush_ready(display);
}

static void draw(lv_display_t *panel, const struct diagnostic_snapshot *state)
{
    int previous = frames;
    diagnostic_view_update(state);
    lv_tick_inc(500);
    lv_timer_handler();
    lv_refr_now(panel);
    assert(frames > previous);
    lv_obj_t *screen = lv_screen_active();
    assert(lv_obj_get_child_count(screen) == 2 * CHECK_COUNT + 4);
    for (unsigned i = 0; i < lv_obj_get_child_count(screen); i++) {
        lv_area_t box;
        lv_obj_get_coords(lv_obj_get_child(screen, i), &box);
        assert(box.x1 >= 0 && box.x2 < WIDTH && box.y1 >= 0 && box.y2 < HEIGHT);
        for (unsigned j = 0; j < i; j++) {
            lv_area_t prior;
            lv_obj_get_coords(lv_obj_get_child(screen, j), &prior);
            assert(box.x1 > prior.x2 || box.y1 > prior.y2 || box.y2 < prior.y1 || box.x2 < prior.x1);
        }
    }
}

int main(int argc, char **argv)
{
    lv_init();
    lv_display_t *panel = lv_display_create(WIDTH, HEIGHT);
    lv_display_set_color_format(panel, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(panel, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(panel, flush);
    struct diagnostic_snapshot state = {.manual = argc > 1};
    diagnostic_view_init(state.manual);
    for (int code = UNCHECKED; code <= CHECK_CRYPTO; code++) {
        for (int i = 0; i < CHECK_COUNT; i++) state.result[i] = code;
        draw(panel, &state);
    }
    state = (struct diagnostic_snapshot){
        .manual = argc > 1, .result = {OK, NO_TIME, NEED_TIME, OK, argc > 1 ? PROBING : WAIT_DHCP}
    };
    draw(panel, &state);
    if (argc > 1) {
        FILE *preview = fopen(argv[1], "wb");
        assert(preview);
        assert(fwrite(buffer, sizeof(buffer), 1, preview) == 1);
        assert(fclose(preview) == 0);
    }
    lv_deinit();
    return 0;
}
