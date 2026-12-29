/* SPDX-License-Identifier: Apache-2.0 */
/* Offline, direct-boot exercise. Only the main thread touches LVGL. */
#include <string.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/multi_heap/shared_multi_heap.h>
#include "disp_backend.h"
#include "dmi_face_lvgl.h"
#include "dmi_subtitles.h"
#include "hw.h"
#include "demo_pcm.h"

static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), talk_gpios);
static dmi_face_view_t face;
static dmi_subtitles_t captions;
static atomic_t active, level, replay;
static K_SEM_DEFINE(start, 0, 1);

static int memory_check(void)
{
    const struct device *flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
    uint32_t word;
    if (!device_is_ready(flash) ||
        flash_read(flash, DT_REG_SIZE(DT_CHOSEN(zephyr_flash)) - sizeof(word),
                   &word, sizeof(word))) return -EIO;
    volatile uint8_t *buf = shared_multi_heap_alloc(SMH_REG_ATTR_EXTERNAL, 256 * 1024);
    if (!buf) return -ENOMEM;
    int rc = 0;
    for (unsigned i = 0; i < 256 * 1024; i++) buf[i] = i ^ (i >> 8) ^ (i >> 16);
    for (unsigned i = 0; i < 256 * 1024; i++) {
        if (buf[i] != (uint8_t)(i ^ (i >> 8) ^ (i >> 16))) {
            rc = -EIO;
            break;
        }
    }
    shared_multi_heap_free((void *)buf);
    return rc;
}

#ifdef DEMO_VOICE
static int next_samples(void *context, int16_t *out, int count)
{
    size_t *cursor = context;
    size_t n = MIN((size_t)count, ARRAY_SIZE(greeting) - *cursor);
    if (!n) return 0;
    memcpy(out, greeting + *cursor, n * sizeof(*out));
    *cursor += n;
    uint8_t peak = dmi_face_pcm_level(out, n, 1);
    if (peak > atomic_get(&level)) atomic_set(&level, peak);
    return (int)n;
}
#endif

static void play(void *a, void *b, void *c)
{
    for (;;) {
        k_sem_take(&start, K_FOREVER);
#ifdef DEMO_VOICE
        size_t cursor = 0;
        struct hw_say_stats stats;
        int rc = hw_spk_stream(next_samples, &cursor, NULL, &stats, NULL);
        printk("DMIS31 ES8311 playback=%d samples=%u late=%u\n",
               rc, stats.samples, stats.late_blocks);
#else
        atomic_set(&level, 160);
        int rc = hw_tone(660, 250);
        printk("DMIS31 ES8311 tone=%d\n", rc);
#endif
        hw_spk_amp(false);
        atomic_clear(&active);
    }
}
K_THREAD_DEFINE(speaker, 6144, play, NULL, NULL, NULL, 3, 0, 0);

static void touched(lv_event_t *event)
{
    atomic_set(&replay, 1);
}

int main(void)
{
    int rc = memory_check();
    printk("DMIS31 flash and 256 KiB PSRAM=%d\n", rc);
    if (rc) return rc;
    const struct disp_backend *panel = disp_backend();
    rc = panel->probe();
    printk("DMIS31 %s %ux%u probe=%d\n", panel->name, panel->width, panel->height, rc);
    if (rc || !lv_display_get_default()) return -ENODEV;
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_scrollable(screen, false);
    dmi_face_attach(&face, screen);
    if (!face.pixels) return -ENOMEM;
    lv_obj_set_clickable(face.canvas, true);
    lv_obj_add_event_cb(face.canvas, touched, LV_EVENT_SHORT_CLICKED, NULL);
    dmi_cc_attach(&captions, screen, 0, NULL);
    lv_timer_handler();
    rc = panel->on(80);
    if (rc) {
        printk("DMIS31 LCD enable failed=%d\n", rc);
        return rc;
    }
    bool wired = gpio_is_ready_dt(&button) && !gpio_pin_configure_dt(&button, GPIO_INPUT);
    bool pressed = false;
    rc = hw_speaker_init();
    hw_volume(40);
    printk("DMIS31 LCD on, ES8311 init=%d button=%d\n", rc, wired);
    static const dmi_face_state_t cycle[] = {
        DMI_FACE_HAPPY, DMI_FACE_IDLE, DMI_FACE_CURIOUS, DMI_FACE_THINKING,
        DMI_FACE_CONFUSED, DMI_FACE_IDLE, DMI_FACE_SLEEPING
    };
    unsigned step = 0;
    bool speaking = false, first = true;
    uint32_t deadline = k_uptime_get_32() + 900;
    k_thread_priority_set(k_current_get(), 11);
    for (;;) {
        uint32_t now = k_uptime_get_32();
        bool down = wired && gpio_pin_get_dt(&button) > 0;
        bool request = (down && !pressed) || atomic_set(&replay, 0);
        pressed = down;
        if (speaking && atomic_get(&active)) {
            dmi_face_level(&face, atomic_set(&level, 0));
        } else if (speaking) {
            speaking = false;
            dmi_cc_clear(&captions);
            deadline = now;
        }
        if (!speaking && (request || (int32_t)(now - deadline) >= 0)) {
            if ((first || request) && !rc) {
                dmi_face_show(&face, DMI_FACE_SPEAKING, 0);
#ifdef DEMO_VOICE
                static const uint8_t hello[] = CONFIG_DMIS31_DEMO_CAPTION;
                dmi_cc_line(&captions, true, hello, sizeof(hello) - 1, 1600);
#endif
                speaking = true;
                step = 0;
                atomic_clear(&level);
                atomic_set(&active, 1);
                k_sem_give(&start);
            } else {
                dmi_face_show(&face, cycle[step], 0);
                printk("DMIS31 face=%u\n", cycle[step]);
                step = (step + 1) % ARRAY_SIZE(cycle);
                deadline = now + 2600;
            }
            first = false;
        }
        lv_timer_handler();
        k_sleep(K_MSEC(12));
    }
}
