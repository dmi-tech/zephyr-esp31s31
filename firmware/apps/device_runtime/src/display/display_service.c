/* SPDX-License-Identifier: Apache-2.0 */
/* Display Service: see display_service.h. */
#include <stdio.h>
#include <string.h>
#include <ff.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/multi_heap/shared_multi_heap.h>
#include <lvgl.h>
#include <lvgl_private.h>	/* lv_display_t.flushing, for disp_wait_flushed() */
#include "display_service.h"
#include "disp_backend.h"
#include "face.h"
#include "anim.h"
#ifdef CONFIG_NETWORKING
#include "hw.h"		/* hw.c owns the SD card in dmis31-display-talk */
#endif

BUILD_ASSERT(DISP_MOODS == MOODS && DISP_CHARACTERS == CHARACTERS, "face.h clips");

static const uint8_t idle_data[] = {
#include "idle.inc"
};
static struct clip fallback, clips[CHARACTERS * MOODS]; /* MIT 0..15, MAM 16..31 */
static FATFS fat;
static struct fs_mount_t card = {
	.type = FS_FATFS, .fs_data = &fat, .mnt_point = "/SD:",
	.flags = FS_MOUNT_FLAG_NO_FORMAT | FS_MOUNT_FLAG_READ_ONLY
};
static atomic_t ready;
static int shown = -1;		/* mood */
static int character;		/* 0 MIT, 1 MAM */
static unsigned shown_intensity = ANIM_INTENSITY;
static char description[40];

static int load_clip(int id)
{
	char path[48];
	struct fs_dirent entry;
	struct fs_file_t file;

	snprintf(path, sizeof(path), "/SD:/ROBOT/DISPLAY/%s/%02d.BIN",
		 characters[id / MOODS], id % MOODS);
	int err = fs_stat(path, &entry);

	if (err) {
		return err;
	}
	if (!entry.size || entry.size > 192 * 1024) {
		return -EFBIG;
	}
	uint8_t *data = shared_multi_heap_alloc(SMH_REG_ATTR_EXTERNAL, entry.size);

	if (!data) {
		return -ENOMEM;
	}
	fs_file_t_init(&file);
	err = fs_open(&file, path, FS_O_READ);
	if (!err) {
		ssize_t n = fs_read(&file, data, entry.size);

		err = fs_close(&file);
		if (n < 0 || (size_t)n != entry.size) {
			err = n < 0 ? n : -EIO;
		}
	}
	if (!err) {
		err = clip_open(&clips[id], data, entry.size);
	}
	if (err) {
		shared_multi_heap_free(data);
	}
	return err;
}

static void preload(void *a, void *b, void *c)
{
#ifdef CONFIG_NETWORKING
	/* hw.c owns the card here (read-write: TALK.TXT, recordings) */
	ARG_UNUSED(card);
	int err = hw_sd_ready() ? 0 : -ENODEV;
#else
	int err = fs_mount(&card);
#endif

	if (err) {
		printk("SD mount failed: %d; using flash idle\n", err);
	} else {
		int loaded = 0;

		for (unsigned i = 0; i < ARRAY_SIZE(clips); i++) {
			err = load_clip(i);
			if (err) {
				printk("SD %s/%02u.BIN failed: %d\n", characters[i / MOODS],
				       i % MOODS, err);
			} else {
				loaded++;
			}
		}
		printk("SD: %d/%u clips cached\n", loaded, (unsigned)ARRAY_SIZE(clips));
	}
	atomic_set(&ready, 1);
}
K_THREAD_DEFINE(loader, 4096, preload, NULL, NULL, NULL, 10, 0, 0);

int disp_init(void)
{
	const struct disp_backend *be = disp_backend();
	int err = be->probe();

	if (err || !lv_display_get_default()) {
		printk("Display %s or LVGL not ready: %d\n", be->name, err);
		return err ? err : -ENODEV;
	}
	uint16_t *pixels = shared_multi_heap_aligned_alloc(SMH_REG_ATTR_EXTERNAL, 8,
						       WIDTH * HEIGHT * 2);
	/* the two pictures of a cross-fade (face.c), 300 KB each */
	uint16_t *from = shared_multi_heap_alloc(SMH_REG_ATTR_EXTERNAL, WIDTH * HEIGHT * 2);
	uint16_t *to = shared_multi_heap_alloc(SMH_REG_ATTR_EXTERNAL, WIDTH * HEIGHT * 2);

	if (!pixels || !from || !to || clip_open(&fallback, idle_data, sizeof(idle_data))) {
		printk("PSRAM allocation or flash asset failed\n");
		return -EIO;
	}
	face_init(pixels, from, to);
	disp_show(0, ANIM_INTENSITY, 0); /* MIT idle from flash until the SD cache is ready */
	lv_timer_handler();
	err = be->on(100);
	if (err) {
		printk("LCD enable failed: %d\n", err);
		return err;
	}
	snprintf(description, sizeof(description), "%s %ux%u", be->name, be->width, be->height);
	return 0;
}

void disp_show(int mood, unsigned intensity, unsigned transition_ms)
{
	if (mood < 0 || mood >= MOODS) {
		return;
	}
	int id = character * MOODS + mood;

	if (!atomic_get(&ready) || !clips[id].frame[0]) {
		printk("Clip %d unavailable; flash idle\n", id);
		face_play(&fallback, 0, intensity, transition_ms, k_uptime_get_32());
	} else {
		face_play(&clips[id], id, intensity, transition_ms, k_uptime_get_32());
	}
	shown = mood;
	shown_intensity = intensity;
}

void disp_set_character(int c)
{
	if (c < 0 || c >= CHARACTERS || c == character) {
		return;
	}
	character = c;
	if (shown >= 0) {
		disp_show(shown, shown_intensity, 0);
	}
}

int disp_character(void)
{
	return character;
}

const char *disp_character_name(void)
{
	return characters[character];
}

int disp_face(void)
{
	return shown;
}

unsigned disp_period_ms(void)
{
	return face_period_ms();
}

void disp_mouth(int level)
{
	face_mouth(level);
	if (level >= 0) {
		/* only the mouth box is invalid now: draw it alone rather than
		 * with the frame step of the next tick (R-LIP02: up to 140 ms)
		 */
		lv_refr_now(NULL);
		disp_wait_flushed();
	}
}

void disp_tick(void)
{
	face_tick(k_uptime_get_32());
	lv_timer_handler();
}

/* As LVGL's own wait_for_flushing() (lv_refr.c). With CONFIG_LV_Z_FLUSH_THREAD
 * Zephyr signals the end of a flush through flush_wait_cb (a semaphore) and
 * never clears "flushing" itself: polling the flag waited for the time-out
 * (~400 ms a call, R-LIP01). Same thread as LVGL, so no race.
 */
void disp_wait_flushed(void)
{
	lv_display_t *d = lv_display_get_default();

	if (!d || !d->flushing) {
		return;
	}
	if (d->flush_wait_cb) {
		d->flush_wait_cb(d);
		d->flushing = 0;
	} else {
		for (int i = 0; d->flushing && i < 200; i++) {
			k_msleep(1);
		}
	}
	d->flushing_last = 0;
}

void disp_backlight(int percent)
{
	(void)disp_backend()->backlight(percent);
}

const char *disp_describe(void)
{
	return description;
}

/* Time a redraw of the whole screen (LVGL render plus SPI to the panel) and of
 * one frame step of the current clip. Runs in the thread
 * that calls LVGL.
 */
void disp_bench(void)
{
	uint32_t total = 0, worst = 0;

	for (int i = 0; i < 5; i++) {
		uint32_t start = k_cycle_get_32();

		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(NULL);
		uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);

		total += us;
		worst = MAX(worst, us);
	}
	printk("Full redraw 480x320: average %u.%01u ms, worst %u.%01u ms (5 runs)\n",
	       total / 5000, total / 500 % 10, worst / 1000, worst / 100 % 10);
	total = worst = 0;
	for (int i = 0; i < FRAMES; i++) {
		uint32_t start = k_cycle_get_32();

		face_tick(k_uptime_get_32() + 330U * (i + 1));
		lv_refr_now(NULL);
		uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);

		total += us;
		worst = MAX(worst, us);
	}
	printk("Clip frame step: average %u.%01u ms, worst %u.%01u ms (%d frames)\n",
	       total / FRAMES / 1000, total / FRAMES / 100 % 10, worst / 1000,
	       worst / 100 % 10, FRAMES);

	/* a 400 ms cross-fade to the next clip (anim.h): its 5 mixed steps, each
	 * timed as mixing (face_tick) plus drawing (LVGL and SPI)
	 */
	enum { FADE_MS = 400, STEPS = FADE_MS / ANIM_BLEND_STEP_MS };
	int back = shown;
	uint32_t mix_worst = 0, t0 = k_uptime_get_32();

	total = worst = 0;
	for (int k = 0; k < STEPS; k++) {
		uint32_t start = k_cycle_get_32();

		if (k == 0) {
			disp_show((shown + 1) % MOODS, ANIM_INTENSITY, FADE_MS);
		} else {
			face_tick(t0 + ANIM_BLEND_STEP_MS * k + 5);
		}
		uint32_t mixed = k_cyc_to_us_floor32(k_cycle_get_32() - start);

		lv_refr_now(NULL);
		uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);

		total += us;
		worst = MAX(worst, us);
		mix_worst = MAX(mix_worst, mixed);
	}
	printk("Fade step (%d ms, %s to %s): average %u.%01u ms, worst %u.%01u ms, mixing up to "
	       "%u.%01u ms (%d steps)\n", FADE_MS, moods[back], moods[shown],
	       total / STEPS / 1000, total / STEPS / 100 % 10, worst / 1000, worst / 100 % 10,
	       mix_worst / 1000, mix_worst / 100 % 10, STEPS);
	disp_show(back, ANIM_INTENSITY, 0);
}
