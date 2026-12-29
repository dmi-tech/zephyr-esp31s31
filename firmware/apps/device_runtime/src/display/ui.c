/*
 * Robot screen on the panel of lcd.h, see ui.h. Renders through gfx in bands
 * of 20 rows (19 KB for the 480-pixel panel), so no frame buffer is needed.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "gfx.h"
#include "lcd.h"
#include "screens.h"
#include "ui.h"

#define BAND_ROWS 20
#define BAND_W_MAX 480

static K_MUTEX_DEFINE(ui_lock);
static uint16_t band[BAND_W_MAX * BAND_ROWS] __aligned(4);
static struct gfx_scene scene;
static struct scr_state cur, next;
static struct gfx_target tgt;
static struct ui_stats stats;
static bool ok;

void ui_begin(void)
{
	if (lcd_init() != 0 || lcd_width() > BAND_W_MAX) {
		return;
	}
	tgt = (struct gfx_target){(int16_t)lcd_width(), (int16_t)lcd_height(), band,
				  ARRAY_SIZE(band), lcd_swap(), lcd_flush, NULL};
	ok = true;
	scr_init(&cur, SCR_BOOT);
	snprintf(cur.text, sizeof(cur.text), "starting...");
	k_mutex_lock(&ui_lock, K_FOREVER);
	scr_build(&scene, &cur, tgt.w, tgt.h);
	gfx_render(&tgt, &scene, (struct gfx_rect){0, 0, tgt.w, tgt.h});
	k_mutex_unlock(&ui_lock);
}

bool ui_ready(void)
{
	return ok;
}

int ui_width(void)
{
	return ok ? tgt.w : 0;
}

int ui_height(void)
{
	return ok ? tgt.h : 0;
}

/* Called with ui_lock held: cur is the new state, area what changed. */
static void draw(struct gfx_rect area)
{
	if (!ok || gfx_empty(area)) {
		return;
	}
	uint32_t t0 = k_cycle_get_32();

	scr_build(&scene, &cur, tgt.w, tgt.h);
	uint32_t px = gfx_render(&tgt, &scene, area);
	uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - t0);

	stats.draws++;
	stats.pixels += px;
	stats.last_px = px;
	stats.last_us = us;
	stats.max_us = MAX(stats.max_us, us);
}

void ui_set(const struct scr_state *st)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	struct gfx_rect r = scr_dirty(&cur, st, tgt.w, tgt.h);

	cur = *st;
	draw(r);
	k_mutex_unlock(&ui_lock);
}

void ui_screen(enum scr_kind kind, const char *word, const char *category, const char *text)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	scr_init(&next, kind);
	snprintf(next.word, sizeof(next.word), "%s", word ? word : "");
	snprintf(next.category, sizeof(next.category), "%s", category ? category : "");
	snprintf(next.text, sizeof(next.text), "%s", text ? text : "");
	ui_set(&next);
	k_mutex_unlock(&ui_lock);
}

void ui_menu(int sel)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	scr_init(&next, SCR_MENU);
	next.sel = sel;
	ui_set(&next);
	k_mutex_unlock(&ui_lock);
}

void ui_scan(const char *title)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	scr_init(&next, SCR_SCAN);
	snprintf(next.title, sizeof(next.title), "%s", title);
	ui_set(&next);
	k_mutex_unlock(&ui_lock);
}

void ui_feedback(int stars, const char *text)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	scr_init(&next, SCR_FEEDBACK);
	next.stars = stars;
	snprintf(next.text, sizeof(next.text), "%s", text);
	ui_set(&next);
	k_mutex_unlock(&ui_lock);
}

void ui_level(int level)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	if (cur.kind == SCR_LISTEN && cur.level != level) {
		next = cur;
		next.level = level;
		ui_set(&next);
	}
	k_mutex_unlock(&ui_lock);
}

int ui_story_sentence(const char *theme, const char *sentence)
{
	struct gfx_rect r;
	int base;

	k_mutex_lock(&ui_lock, K_FOREVER);
	if (cur.kind != SCR_STORY || strcmp(cur.word, theme)) {
		scr_init(&cur, SCR_STORY);
		snprintf(cur.word, sizeof(cur.word), "%s", theme);
		base = scr_story_sentence(&cur, sentence, tgt.w, tgt.h, NULL);
		r = (struct gfx_rect){0, 0, tgt.w, tgt.h};
	} else {
		base = scr_story_sentence(&cur, sentence, tgt.w, tgt.h, &r);
	}
	draw(r);
	k_mutex_unlock(&ui_lock);
	return base;
}

void ui_story_mark(int word)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	if (cur.kind == SCR_STORY) {
		draw(scr_story_mark(&cur, word, tgt.w, tgt.h));
	}
	k_mutex_unlock(&ui_lock);
}

void ui_get_stats(struct ui_stats *s, bool reset)
{
	k_mutex_lock(&ui_lock, K_FOREVER);
	*s = stats;
	if (reset) {
		memset(&stats, 0, sizeof(stats));
	}
	k_mutex_unlock(&ui_lock);
}
