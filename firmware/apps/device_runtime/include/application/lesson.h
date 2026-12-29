/*
 * Lesson Manager of the English robot (plan section 4.3), as a pure state
 * machine: lesson_handle() takes one event and returns the actions to run.
 * It touches no hardware, so the same code is driven by the board threads
 * and by the PC self-test.
 *
 * Modes:
 *   story      show a card -> the robot tells a story about it
 *   flashcard  show a card -> the robot shows and says the word
 *   repeat     show a card -> robot says it, child repeats, robot scores it
 *   quiz       robot asks for a word -> child shows the matching card
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_LESSON_H
#define DMIS31_ROBOT_LESSON_H

#include <stdbool.h>
#include <stdint.h>

#define LESSON_SCAN_MS 30000	/* waiting for a card */
#define LESSON_LISTEN_WAIT_MS 6000	/* the child may start speaking this late */
/* Backstop: the listener reports silence itself, and a started utterance may
 * run past the wait. Must outlast the longest hw_listen() (checked in main.c).
 */
#define LESSON_LISTEN_MS 13000
#define LESSON_FEEDBACK_MS 2000	/* stars on screen */
#define LESSON_MAX_ACTIONS 6

enum lesson_state { LS_IDLE, LS_SCAN, LS_PRESENT, LS_LISTEN, LS_FEEDBACK, LS_STORY, LS__N };
enum lesson_mode { LM_STORY, LM_FLASHCARD, LM_REPEAT, LM_QUIZ, LM__N };

enum lesson_ev {
	EV_MODE,	/* arg = mode */
	EV_CARD,	/* arg = theme index, from the QR reader */
	EV_BUTTON,	/* talk button (IO60) */
	EV_MENU,	/* "MENU" card or long press: back to IDLE */
	EV_TIMEOUT,
	EV_SPEECH_DONE,	/* the speaker finished what PRESENT/FEEDBACK said */
	EV_STORY_DONE,	/* story finished (spoken to the end, or stopped) */
	EV_VOICE,	/* arg = pronunciation score 0..100, from VAD/ASR */
	EV_STORY_FAIL,	/* the story could not start */
	EV__N
};

enum lesson_act {
	ACT_CAMERA_ON,
	ACT_CAMERA_OFF,
	ACT_SHOW_MENU,
	ACT_SHOW_CARD,	/* arg = theme */
	ACT_SAY_WORD,	/* arg = theme */
	ACT_ASK_WORD,	/* arg = theme: "Show me the ..." */
	ACT_STORY_START,	/* arg = theme */
	ACT_STORY_STOP,
	ACT_LISTEN_START,
	ACT_LISTEN_STOP,
	ACT_FEEDBACK,	/* arg = stars 0..3 */
	ACT_TIMER,	/* arg = ms; 0 cancels */
	ACT__N
};

struct lesson_action {
	enum lesson_act act;
	int arg;
};

struct lesson_event {
	enum lesson_ev ev;
	int arg;
	/* lesson.step this answers (timer, prompt, story, listener); an event of
	 * an earlier step is ignored. 0 = not tied to a step (card, button).
	 */
	uint16_t step;
};

#define LESSON_MAX_THEMES 128

struct lesson {
	enum lesson_state state;
	enum lesson_mode mode;
	uint16_t step;		/* changes with every handled event, never 0 after one */
	int theme;		/* current card, -1 none */
	int target;		/* quiz: word asked for */
	int n_themes;
	uint32_t rng;
	/* progress, saved to SD later (R-U03) */
	uint16_t seen[LESSON_MAX_THEMES];
	uint16_t correct[LESSON_MAX_THEMES];
	uint32_t stars;
};

void lesson_init(struct lesson *l, int n_themes, uint32_t seed);
/* Returns the number of actions written to out (at most LESSON_MAX_ACTIONS). */
int lesson_handle(struct lesson *l, const struct lesson_event *e, struct lesson_action *out);

/* Stars for a pronunciation score. */
int lesson_stars(int score);

const char *lesson_state_name(enum lesson_state s);
const char *lesson_mode_name(enum lesson_mode m);
const char *lesson_ev_name(enum lesson_ev e);
const char *lesson_act_name(enum lesson_act a);

#endif
