/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Lesson Manager in dmis31-display-talk (plan stage 6): the robot app's
 * state machine (apps/dmis31_robot/src/lesson.c) runs here with the face, the
 * voice pack and the microphone of this image. Each action also gives the
 * character a face (lesson_face.h), which main.c draws when no talk turn is on.
 *
 * Not in this image (yet): the camera and QR reader, so "lesson card <word>"
 * stands for showing a card; the story mode (no language model here); saving
 * progress. The talk button stays with the talk link: "lesson button" stands
 * for a short press.
 *
 * Threads: lesson (priority 6) handles one event at a time; say (7) speaks
 * with hw_say(); listen (4, as the robot app) runs hw_listen(). hw.c's
 * audio_lock keeps them and the talk link off the codec at the same time.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include "hw.h"
#include "lesson.h"
#include "lesson_face.h"
#include "lesson_run.h"
#include "net_talk.h"
#include "prompts.h"
#include "talk.h"
#include "vad.h"

/* hw_listen(): settle, calibrate, wait, then finish a started utterance */
BUILD_ASSERT(LESSON_LISTEN_MS >= 500 + VAD_CAL_MS + LESSON_LISTEN_WAIT_MS + VAD_MAX_MS);

static struct lesson lesson;
static K_MUTEX_DEFINE(lesson_lock);
K_MSGQ_DEFINE(ev_q, sizeof(struct lesson_event), 8, 4);

/* the face asked for by the last action: seq changes with every new one */
static struct {
	atomic_t seq;
	int mood;
	unsigned intensity;
} face;
static atomic_t active;	/* a lesson is running (not in IDLE) */

static void post(enum lesson_ev ev, int arg, uint16_t step)
{
	struct lesson_event e = {ev, arg, step};

	if (k_msgq_put(&ev_q, &e, K_NO_WAIT)) {
		net_talk_log("[lesson] queue full: %s dropped\n", lesson_ev_name(ev));
	}
}

/* ------------------------------------------------------------ timer */
static uint16_t timer_step;

static void timer_expired(struct k_timer *t)
{
	ARG_UNUSED(t);
	post(EV_TIMEOUT, 0, timer_step);
}
K_TIMER_DEFINE(lesson_timer, timer_expired, NULL);

/* -------------------------------------------------------------- say */
struct say_msg {
	char text[64];
	uint16_t step;	/* EV_SPEECH_DONE for this step when spoken, 0: none */
};
K_MSGQ_DEFINE(say_q, sizeof(struct say_msg), 4, 4);
static atomic_t say_stop;

static void say(const char *text, uint16_t step)
{
	struct say_msg m = {.step = step};

	snprintf(m.text, sizeof(m.text), "%s", text);
	if (k_msgq_put(&say_q, &m, K_MSEC(100))) {
		net_talk_log("[lesson] say queue full\n");
	}
}

static void say_thread(void *a, void *b, void *c)
{
	struct say_msg m;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_msgq_get(&say_q, &m, K_FOREVER);
		atomic_set(&say_stop, 0);
		int r = hw_say(m.text, NULL, &say_stop, NULL);

		net_talk_log("[lesson] said \"%s\" (%d)\n", m.text, r);
		if (m.step) {
			post(EV_SPEECH_DONE, 0, m.step);	/* also without a voice pack */
		}
	}
}
K_THREAD_DEFINE(lesson_say, 3072, say_thread, NULL, NULL, NULL, 7, 0, 0);

/* ----------------------------------------------------------- listen */
static K_SEM_DEFINE(listen_go, 0, 1);
static atomic_t listen_stop;
static uint16_t listen_step;

static void listen_thread(void *a, void *b, void *c)
{
	struct vad v;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_sem_take(&listen_go, K_FOREVER);
		atomic_set(&listen_stop, 0);
		uint16_t step = listen_step;
		int r = hw_listen(LESSON_LISTEN_WAIT_MS, &v, &listen_stop);

		if (atomic_get(&listen_stop)) {
			continue;	/* the lesson moved on */
		}
		if (r == VAD_END) {
			int score = vad_score(&v, 600);	/* a card word takes ~0.6 s */

			net_talk_log("[lesson] heard %d ms, mean %d dBFS, score %d\n", v.utt_ms,
				     v.utt_mean_cdb / 100, score);
			post(EV_VOICE, score, step);
		} else {
			net_talk_log("[lesson] heard nothing (%d)\n", r);
			post(EV_TIMEOUT, 0, step);
		}
	}
}
K_THREAD_DEFINE(lesson_listen, 3072, listen_thread, NULL, NULL, NULL, 4, 0, 0);

/* ----------------------------------------------------------- lesson */
/* One face per batch of actions: the last one that has a face. */
static void show(const struct lesson_action *acts, int n)
{
	int mood = -1;
	unsigned intensity = 0;

	for (int i = 0; i < n; i++) {
		struct lesson_face f = lesson_face_of(&acts[i]);

		if (f.emotion && talk_emotion_id(f.emotion) >= 0) {
			mood = talk_emotion_id(f.emotion);
			intensity = f.intensity;
		}
	}
	if (mood >= 0) {
		face.mood = mood;
		face.intensity = intensity;
		atomic_inc(&face.seq);
	}
}

static void run_action(const struct lesson_action *a, uint16_t step)
{
	static const char *const praise[] = {"Let's try again!", "Good try!", "Good job!",
					     "Great job!"};
	char buf[64];

	switch (a->act) {
	case ACT_CAMERA_ON:
		net_talk_log("[lesson] %s: show a card (lesson card <word>)\n",
			     lesson_mode_name(lesson.mode));
		break;
	case ACT_SHOW_CARD:
		net_talk_log("[lesson] card %s\n", THEMES[a->arg].word);
		break;
	case ACT_SAY_WORD:
		say(THEMES[a->arg].word, step);
		break;
	case ACT_ASK_WORD: {
		const char *cat = THEME_CATEGORY[THEMES[a->arg].category];
		const char *pre = !strcmp(cat, "color")    ? "the color "
				  : !strcmp(cat, "number") ? "the number "
							   : "the ";

		snprintf(buf, sizeof(buf), "Show me %s%s!", pre, THEMES[a->arg].word);
		net_talk_log("[lesson] asks for %s\n", THEMES[a->arg].word);
		say(buf, step);
		break;
	}
	case ACT_LISTEN_START:
		listen_step = step;
		k_sem_give(&listen_go);
		break;
	case ACT_LISTEN_STOP:
		atomic_set(&listen_stop, 1);
		break;
	case ACT_FEEDBACK: {
		int s = CLAMP(a->arg, 0, 3);

		net_talk_log("[lesson] feedback %d stars, total %u\n", s, lesson.stars);
		say(praise[s], 0);
		break;
	}
	case ACT_SHOW_MENU:
		atomic_set(&say_stop, 1);
		atomic_set(&listen_stop, 1);
		break;
	case ACT_TIMER:
		k_timer_stop(&lesson_timer);
		if (a->arg > 0) {
			timer_step = step;
			k_timer_start(&lesson_timer, K_MSEC(a->arg), K_NO_WAIT);
		}
		break;
	default:	/* camera_off; story: not in this image */
		break;
	}
}

static void lesson_thread(void *a, void *b, void *c)
{
	struct lesson_event e;
	struct lesson_action acts[LESSON_MAX_ACTIONS];

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	lesson_init(&lesson, THEME_N, k_cycle_get_32());
	for (;;) {
		k_msgq_get(&ev_q, &e, K_FOREVER);
		k_mutex_lock(&lesson_lock, K_FOREVER);
		enum lesson_state from = lesson.state;
		int n = lesson_handle(&lesson, &e, acts);
		enum lesson_state to = lesson.state;
		uint16_t step = lesson.step;

		atomic_set(&active, to != LS_IDLE);
		k_mutex_unlock(&lesson_lock);
		if (n == 0) {
			net_talk_log("[lesson] %s ignored in %s\n", lesson_ev_name(e.ev),
				     lesson_state_name(from));
			continue;
		}
		net_talk_log("[lesson] %s(%d): %s -> %s\n", lesson_ev_name(e.ev), e.arg,
			     lesson_state_name(from), lesson_state_name(to));
		for (int i = 0; i < n; i++) {
			run_action(&acts[i], step);
		}
		show(acts, n);
	}
}
K_THREAD_DEFINE(lesson_tid, 3072, lesson_thread, NULL, NULL, NULL, 6, 0, 0);

bool lesson_run_face(int *mood, unsigned *intensity)
{
	static atomic_val_t shown;
	atomic_val_t seq = atomic_get(&face.seq);

	if (seq == shown) {
		return false;
	}
	shown = seq;
	*mood = face.mood;
	*intensity = face.intensity;
	return true;
}

bool lesson_run_active(void)
{
	return atomic_get(&active);
}

/* ------------------------------------------------------------ shell */
static int find_theme(const char *w)
{
	for (int i = 0; i < THEME_N; i++) {
		if (!strcmp(THEMES[i].word, w)) {
			return i;
		}
	}
	return -1;
}

static int cmd_lesson(const struct shell *sh, size_t argc, char **argv)
{
	if (argc == 1 || !strcmp(argv[1], "status")) {
		k_mutex_lock(&lesson_lock, K_FOREVER);
		shell_print(sh, "[lesson] %s, mode %s, card %s, stars %u, step %u",
			    lesson_state_name(lesson.state), lesson_mode_name(lesson.mode),
			    lesson.theme >= 0 ? THEMES[lesson.theme].word : "-", lesson.stars,
			    lesson.step);
		k_mutex_unlock(&lesson_lock);
		return 0;
	}
	if (!strcmp(argv[1], "mode") && argc == 3) {
		for (int m = 0; m < LM__N; m++) {
			if (!strcmp(argv[2], lesson_mode_name((enum lesson_mode)m))) {
				if (m == LM_STORY) {
					shell_error(sh, "story: no language model in this image");
					return -ENOTSUP;
				}
				post(EV_MODE, m, 0);
				return 0;
			}
		}
		shell_error(sh, "modes: flashcard repeat quiz");
		return -EINVAL;
	}
	if (!strcmp(argv[1], "card") && argc == 3) {
		int t = find_theme(argv[2]);

		if (t < 0) {
			shell_error(sh, "no card \"%s\" (e.g. cat, dog, red, five)", argv[2]);
			return -EINVAL;
		}
		post(EV_CARD, t, 0);
		return 0;
	}
	if (!strcmp(argv[1], "voice") && argc == 3) {
		/* a pronunciation score as if heard (the listener keeps its step) */
		atomic_set(&listen_stop, 1);
		post(EV_VOICE, atoi(argv[2]), listen_step);
		return 0;
	}
	if (!strcmp(argv[1], "button") && argc == 2) {
		post(EV_BUTTON, 0, 0);
		return 0;
	}
	if (!strcmp(argv[1], "menu") && argc == 2) {
		post(EV_MENU, 0, 0);
		return 0;
	}
	shell_error(sh, "lesson [status] | mode flashcard|repeat|quiz | card <word> | "
			"voice <0-100> | button | menu");
	return -EINVAL;
}
SHELL_CMD_ARG_REGISTER(lesson, NULL,
		       "status | mode flashcard|repeat|quiz | card <word> | voice <0-100> | "
		       "button | menu", cmd_lesson, 1, 2);
