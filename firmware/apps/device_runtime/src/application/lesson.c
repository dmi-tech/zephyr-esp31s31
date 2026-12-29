/*
 * Lesson Manager state machine. See lesson.h.
 *
 *   IDLE --mode--> SCAN (quiz: PRESENT asks for a word first)
 *   SCAN --card--> STORY (story) | PRESENT (flashcard, repeat) | FEEDBACK (quiz)
 *   PRESENT --spoken--> SCAN (flashcard) | LISTEN (repeat) | SCAN (quiz)
 *   LISTEN --voice/button/timeout--> FEEDBACK
 *   STORY --done/button--> FEEDBACK;  STORY --cannot start--> IDLE
 *   FEEDBACK --timeout--> SCAN (quiz: PRESENT with a new word)
 *   SCAN --mode card--> SCAN or PRESENT in the new mode
 *   SCAN --timeout--> IDLE;  any --menu--> IDLE
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "lesson.h"

#include <string.h>

struct out {
	struct lesson_action *a;
	int n;
};

static void act(struct out *o, enum lesson_act a, int arg)
{
	if (o->n < LESSON_MAX_ACTIONS) {
		o->a[o->n].act = a;
		o->a[o->n].arg = arg;
		o->n++;
	}
}

static int pick_target(struct lesson *l)
{
	uint32_t x = l->rng;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	l->rng = x;
	return (int)(x % (uint32_t)l->n_themes);
}

int lesson_stars(int score)
{
	return score >= 80 ? 3 : score >= 60 ? 2 : score >= 40 ? 1 : 0;
}

void lesson_init(struct lesson *l, int n_themes, uint32_t seed)
{
	memset(l, 0, sizeof(*l));
	l->state = LS_IDLE;
	l->theme = -1;
	l->target = -1;
	l->n_themes = n_themes > LESSON_MAX_THEMES ? LESSON_MAX_THEMES : n_themes;
	l->rng = seed ? seed : 1;
}

static void to_scan(struct lesson *l, struct out *o)
{
	l->state = LS_SCAN;
	act(o, ACT_CAMERA_ON, 0);
	act(o, ACT_TIMER, LESSON_SCAN_MS);
}

static void to_quiz_question(struct lesson *l, struct out *o)
{
	l->state = LS_PRESENT;
	l->target = pick_target(l);
	act(o, ACT_CAMERA_OFF, 0);
	act(o, ACT_ASK_WORD, l->target);
}

static void to_feedback(struct lesson *l, struct out *o, int stars)
{
	l->state = LS_FEEDBACK;
	l->stars += (uint32_t)stars;
	act(o, ACT_FEEDBACK, stars);
	act(o, ACT_TIMER, LESSON_FEEDBACK_MS);
}

static void to_idle(struct lesson *l, struct out *o)
{
	switch (l->state) {
	case LS_STORY:
		act(o, ACT_STORY_STOP, 0);
		break;
	case LS_LISTEN:
		act(o, ACT_LISTEN_STOP, 0);
		break;
	case LS_SCAN:
		act(o, ACT_CAMERA_OFF, 0);
		break;
	default:
		break;
	}
	l->state = LS_IDLE;
	l->theme = -1;
	act(o, ACT_TIMER, 0);
	act(o, ACT_SHOW_MENU, 0);
}

static int handle(struct lesson *l, const struct lesson_event *e, struct lesson_action *out)
{
	struct out o = {out, 0};

	if (e->ev == EV_MENU) {
		to_idle(l, &o);
		return o.n;
	}
	switch (l->state) {
	case LS_IDLE:
		if (e->ev == EV_MODE && e->arg >= 0 && e->arg < LM__N) {
			l->mode = (enum lesson_mode)e->arg;
		} else if (e->ev != EV_BUTTON) {
			break;	/* the button starts the last mode */
		}
		if (l->mode == LM_QUIZ) {
			to_quiz_question(l, &o);
		} else {
			to_scan(l, &o);
		}
		break;

	case LS_SCAN:
		if (e->ev == EV_TIMEOUT) {
			to_idle(l, &o);
		} else if (e->ev == EV_MODE && e->arg >= 0 && e->arg < LM__N) {
			/* a mode card: the camera only runs here */
			l->mode = (enum lesson_mode)e->arg;
			act(&o, ACT_TIMER, 0);
			if (l->mode == LM_QUIZ) {
				to_quiz_question(l, &o);
			} else {
				to_scan(l, &o);
			}
		} else if (e->ev == EV_CARD && e->arg >= 0 && e->arg < l->n_themes) {
			l->theme = e->arg;
			l->seen[e->arg]++;
			act(&o, ACT_TIMER, 0);
			act(&o, ACT_CAMERA_OFF, 0);
			if (l->mode == LM_STORY) {
				l->state = LS_STORY;
				act(&o, ACT_SHOW_CARD, e->arg);
				act(&o, ACT_STORY_START, e->arg);
			} else if (l->mode == LM_QUIZ) {
				bool ok = e->arg == l->target;

				l->correct[l->target] += ok;
				to_feedback(l, &o, ok ? 3 : 0);
			} else {
				l->state = LS_PRESENT;
				act(&o, ACT_SHOW_CARD, e->arg);
				act(&o, ACT_SAY_WORD, e->arg);
			}
		}
		break;

	case LS_PRESENT:
		if (e->ev == EV_SPEECH_DONE) {
			if (l->mode == LM_REPEAT) {
				l->state = LS_LISTEN;
				act(&o, ACT_LISTEN_START, 0);
				act(&o, ACT_TIMER, LESSON_LISTEN_MS);
			} else {
				to_scan(l, &o);	/* flashcard: next card; quiz: find the card */
			}
		}
		break;

	case LS_LISTEN:
		if (e->ev == EV_VOICE || e->ev == EV_TIMEOUT || e->ev == EV_BUTTON) {
			int stars = e->ev == EV_VOICE ? lesson_stars(e->arg) : 0;

			act(&o, ACT_TIMER, 0);
			act(&o, ACT_LISTEN_STOP, 0);
			if (stars >= 2 && l->theme >= 0) {
				l->correct[l->theme]++;
			}
			to_feedback(l, &o, stars);
		}
		break;

	case LS_STORY:
		if (e->ev == EV_BUTTON) {
			act(&o, ACT_STORY_STOP, 0);
			to_feedback(l, &o, 1);
		} else if (e->ev == EV_STORY_DONE) {
			to_feedback(l, &o, 3);
		} else if (e->ev == EV_STORY_FAIL) {
			l->state = LS_PRESENT;	/* no story of ours to stop */
			to_idle(l, &o);
		}
		break;

	case LS_FEEDBACK:
		if (e->ev == EV_TIMEOUT || e->ev == EV_BUTTON) {
			act(&o, ACT_TIMER, 0);
			if (l->mode == LM_QUIZ) {
				to_quiz_question(l, &o);
			} else {
				to_scan(l, &o);
			}
		}
		break;

	default:
		break;
	}
	return o.n;
}

int lesson_handle(struct lesson *l, const struct lesson_event *e, struct lesson_action *out)
{
	if (e->step != 0 && e->step != l->step) {
		return 0;	/* late answer to a step that is over */
	}
	int n = handle(l, e, out);

	if (n > 0 && ++l->step == 0) {
		l->step = 1;
	}
	return n;
}

const char *lesson_state_name(enum lesson_state s)
{
	static const char *const n[] = {"IDLE", "SCAN", "PRESENT", "LISTEN", "FEEDBACK", "STORY"};

	return (unsigned)s < LS__N ? n[s] : "?";
}

const char *lesson_mode_name(enum lesson_mode m)
{
	static const char *const n[] = {"story", "flashcard", "repeat", "quiz"};

	return (unsigned)m < LM__N ? n[m] : "?";
}

const char *lesson_ev_name(enum lesson_ev e)
{
	static const char *const n[] = {"mode", "card", "button", "menu", "timeout",
					"speech_done", "story_done", "voice", "story_fail"};

	return (unsigned)e < EV__N ? n[e] : "?";
}

const char *lesson_act_name(enum lesson_act a)
{
	static const char *const n[] = {"camera_on", "camera_off", "show_menu", "show_card",
					"say_word", "ask_word", "story_start", "story_stop",
					"listen_start", "listen_stop", "feedback", "timer"};

	return (unsigned)a < ACT__N ? n[a] : "?";
}
