/*
 * Screen of the robot: the current scr_state (screens.h) on the panel of
 * lcd.h, redrawn only where it changed. Thread safe (one mutex).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_UI_H
#define DMIS31_ROBOT_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "screens.h"

void ui_begin(void);
bool ui_ready(void);
int ui_width(void);
int ui_height(void);

/* Shows st: whole screen when the kind changes, else only what changed. */
void ui_set(const struct scr_state *st);
/* Shortcuts building a state of that kind. word/category may be NULL. */
void ui_screen(enum scr_kind kind, const char *word, const char *category, const char *text);
void ui_menu(int sel);
void ui_scan(const char *title);
void ui_feedback(int stars, const char *text);
void ui_level(int level);

/* Story page: a new sentence (opens the story screen for theme if needed).
 * Returns the index of its first word for ui_story_mark().
 */
int ui_story_sentence(const char *theme, const char *sentence);
void ui_story_mark(int word);

struct ui_stats {
	uint32_t draws;		/* renders */
	uint32_t pixels;	/* pixels flushed, all renders */
	uint32_t last_px;	/* last render */
	uint32_t last_us;
	uint32_t max_us;
};
void ui_get_stats(struct ui_stats *s, bool reset);

#endif
