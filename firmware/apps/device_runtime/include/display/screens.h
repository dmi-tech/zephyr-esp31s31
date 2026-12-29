/*
 * Screens of the robot (plan 4.1 "UI renderer"): the state of what is shown,
 * turned into a gfx display list. Two layouts: the 4.3" 480x272 panel and,
 * until that arrives, the board's 160x80 ST7735S (anything narrower than 320
 * pixels uses the small layout).
 *
 * The story page shows the sentence being read. Words already read are dark,
 * the word being read sits on a yellow mark, the rest are grey. Moving the
 * mark redraws only the old and the new word box (scr_dirty).
 *
 * Plain C, shared with the PC harness.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_SCREENS_H
#define DMIS31_ROBOT_SCREENS_H

#include <stdbool.h>

#include "gfx.h"

enum scr_kind {
	SCR_BOOT,	/* text = status line */
	SCR_MENU,	/* sel = highlighted mode 0..3 */
	SCR_SCAN,	/* title = mode name; waiting for a card */
	SCR_CARD,	/* word + category (flashcard, repeat) */
	SCR_ASK,	/* quiz: "Show me ..." in text, word */
	SCR_LISTEN,	/* word + microphone level */
	SCR_FEEDBACK,	/* stars 0..3, text = praise */
	SCR_STORY,	/* word = theme, page text with the reading mark */
	SCR__N,
};

#define SCR_TEXT_MAX 480
#define SCR_WORD_MAX 24
#define SCR_PAGE_WORDS 96

struct scr_state {
	enum scr_kind kind;
	char word[SCR_WORD_MAX];
	char category[12];
	char title[24];
	char text[SCR_TEXT_MAX];
	int sel;
	int level;		/* 0..100 */
	int stars;		/* 0..3 */
	/* story page */
	int first;		/* first word of text shown on this page */
	int mark;		/* word being read (index into text), -1 none */
};

struct scr_word {
	int16_t off, len;	/* in text */
	struct gfx_rect box;
};

void scr_init(struct scr_state *st, enum scr_kind kind);

/* Builds the display list of st for a w x h screen. */
void scr_build(struct gfx_scene *sc, const struct scr_state *st, int w, int h);

/* Story page: starts reading a new sentence. It is added to the page if it
 * fits, else it opens a new page. Returns the index of its first word; the
 * mark moves to it. *dirty (may be NULL) gets the area to redraw.
 */
int scr_story_sentence(struct scr_state *st, const char *sentence, int w, int h,
		       struct gfx_rect *dirty);
/* Moves the mark to word index i (as counted by scr_story_sentence). Turns
 * the page when i is past its last line. Returns the area to redraw: just the
 * two word boxes, or the whole screen when the page turned.
 */
struct gfx_rect scr_story_mark(struct scr_state *st, int i, int w, int h);
/* Words of the page as laid out on screen; returns how many fit. */
int scr_story_layout(const struct scr_state *st, int w, int h, struct scr_word *out, int max);

/* Area that changed between two states of the same kind; whole screen when
 * the kind differs or nothing finer is known.
 */
struct gfx_rect scr_dirty(const struct scr_state *a, const struct scr_state *b, int w, int h);

/* Colour swatch for a colour word, false if the word is not a colour. */
bool scr_word_color(const char *word, gfx_color *c);

#endif
