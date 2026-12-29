/*
 * Self-tests that need no model and no peripherals: the story engine against
 * a scripted fake model, the Lesson Manager against scripted sessions, the
 * screens (layout, partial redraw), the card reader on synthetic frames, and
 * the audio, speech, progress and I/O logic on synthetic signals.
 * Run by "all" on the board and by "robot_host selftest" on the PC.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "selftest.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "audio.h"
#include "audio_mgr.h"
#include "denoise.h"
#include "emotion.h"
#include "gfx.h"
#include "progress.h"
#include "robot_io.h"
#include "tts.h"
#include "vad.h"
#include "lesson.h"
#include "lesson_face.h"
#include "screens.h"
#include "story.h"
#include "talk.h"
#include "testcards.h"
#include "testframe.h"
#include "vision.h"
#include "ws.h"

static selftest_out_fn out_fn;

#define MAX_I(a, b) ((a) > (b) ? (a) : (b))

static void line(const char *fmt, ...)
{
	char buf[200];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	out_fn(buf);
}

/* ----------------------------------------------------------- fake model */
/* A bigram "model": the logits after token t favour next[t], then alt[t].
 * The script exercises every filter path:
 *   "The dog" was k|ill|ed      -> banned 3-token word, rewind, " very"
 *   happy -> "é"                -> masked non-ASCII token, falls back to "."
 *   "Yes!" she smiled -> " gun" -> masked single-token banned word, "!"
 */
enum { T_EOS, T_THE, T_DOG, T_WAS, T_K, T_ILL, T_ED, T_HAPPY, T_VERY, T_DOT, T_OQ, T_YES,
       T_EXQ, T_SHE, T_SMILED, T_EX, T_E_ACUTE, T_GUN, T_N };

static const char *const fake_text[T_N] = {
	"", "The", " dog", " was", " k", "ill", "ed", " happy", " very", ".", " \"", "Yes",
	"!\"", " she", " smiled", "!", "\xc3\xa9", " gun"};
static const int8_t fake_next[T_N] = {
	[T_DOG] = T_WAS, [T_WAS] = T_K, [T_K] = T_ILL, [T_ILL] = T_ED, [T_ED] = T_HAPPY,
	[T_VERY] = T_HAPPY, [T_HAPPY] = T_E_ACUTE, [T_DOT] = T_OQ, [T_OQ] = T_YES,
	[T_YES] = T_EXQ, [T_EXQ] = T_SHE, [T_SHE] = T_SMILED, [T_SMILED] = T_GUN, [T_EX] = T_EOS};
static const int8_t fake_alt[T_N] = {[T_WAS] = T_VERY, [T_HAPPY] = T_DOT, [T_SMILED] = T_EX};

static unsigned char fake_blob[64];
static unsigned int fake_off[T_N + 1];
static float fake_logits[T_N];
static int fake_steps, stop_after;
static char got[2][64];
static int n_got;

static const float *fake_forward(void *ctx, int token, int pos)
{
	(void)ctx;
	(void)pos;
	fake_steps++;
	for (int i = 0; i < T_N; i++) {
		fake_logits[i] = 0.f;
	}
	fake_logits[fake_alt[token]] = 5.f;
	fake_logits[fake_next[token]] = 10.f;
	return fake_logits;
}

static void fake_sentence(void *ctx, const char *s, int len, int index)
{
	(void)ctx;
	(void)index;
	if (n_got < 2) {
		snprintf(got[n_got], sizeof(got[0]), "%.*s", len, s);
	}
	n_got++;
}

static bool fake_stop(void *ctx)
{
	(void)ctx;
	return stop_after >= 0 && fake_steps >= stop_after;
}

static struct story st;
static uint32_t fake_mask[1];

static int check(bool ok, const char *name, const char *detail)
{
	line("%s %s %s", ok ? "[PASS]" : "[FAIL]", name, detail);
	return ok ? 0 : 1;
}

static int story_tests(void)
{
	static const uint16_t prompt[] = {T_THE, T_DOG};
	struct story_model m = {.forward = fake_forward, .vocab_n = T_N, .seq_len = 64, .eos = T_EOS,
				.vocab_blob = fake_blob, .vocab_off = fake_off};
	struct story_sink sink = {.on_sentence = fake_sentence, .should_stop = fake_stop};
	struct story_params p = STORY_PARAMS_DEFAULT;
	struct story_result r;
	char d[256];
	int fail = 0, n = 0;

	for (int i = 0; i < T_N; i++) {
		fake_off[i] = (unsigned)n;
		memcpy(fake_blob + n, fake_text[i], strlen(fake_text[i]));
		n += (int)strlen(fake_text[i]);
	}
	fake_off[T_N] = (unsigned)n;
	int masked = story_init(&st, &m, fake_mask);

	snprintf(d, sizeof(d), "%d masked (want 2: non-ASCII, \"gun\")", masked);
	fail += check(masked == 2, "STORY mask", d);

	p.top_k = 1;
	n_got = 0;
	fake_steps = 0;
	stop_after = -1;
	story_run(&st, &p, prompt, 2, "happy", &sink, &r);
	bool ok = r.end == STORY_END_EOS && n_got == 2 && r.rewinds == 1 &&
		  !strcmp(got[0], "The dog was very happy.") &&
		  !strcmp(got[1], "\"Yes!\" she smiled!") && r.words == 6 && r.theme_hits == 1;
	snprintf(d, sizeof(d), "end=%s rewinds=%d words=%d hits=%d | %s | %s",
		 story_end_name(r.end), r.rewinds, r.words, r.theme_hits, n_got > 0 ? got[0] : "",
		 n_got > 1 ? got[1] : "");
	fail += check(ok, "STORY filter", d);

	p.max_words = 3;
	n_got = 0;
	story_run(&st, &p, prompt, 2, "", &sink, &r);
	snprintf(d, sizeof(d), "max_words=3 -> end=%s sentences=%d", story_end_name(r.end),
		 r.sentences);
	fail += check(r.end == STORY_END_LENGTH && r.sentences == 1, "STORY length", d);

	p.max_words = 100;
	n_got = 0;
	fake_steps = 0;
	stop_after = 4;
	story_run(&st, &p, prompt, 2, "", &sink, &r);
	snprintf(d, sizeof(d), "stop after %d steps -> end=%s sentences=%d", stop_after,
		 story_end_name(r.end), r.sentences);
	fail += check(r.end == STORY_END_STOP && r.sentences == 0 && fake_steps == 4, "STORY stop",
		      d);
	stop_after = -1;

	static const char *const words[] = {"Killed", "died", "skill", "diet", "happy",
					    "monster's", "dead'", "cat's", "he'll"};
	static const bool want[] = {true, true, false, false, false, true, true, false, false};
	bool wok = true;

	for (int i = 0; i < (int)(sizeof(want) / sizeof(want[0])); i++) {
		wok &= story_word_banned(words[i], (int)strlen(words[i])) == want[i];
	}
	fail += check(wok, "STORY words", "Killed/died/monster's/dead' banned; skill/diet/happy/cat's/he'll allowed");
	return fail;
}

/* --------------------------------------------------------------- lessons */
struct step {
	enum lesson_ev ev;
	int arg;
	enum lesson_state want;
	int want_act;	/* an action that must be emitted, or -1 */
	int want_arg;	/* its argument, or -1 for any */
};

static int run_session(const char *name, const struct step *s, int n, struct lesson *l)
{
	char d[256];

	for (int i = 0; i < n; i++) {
		struct lesson_event e = {s[i].ev, s[i].arg, 0};
		struct lesson_action a[LESSON_MAX_ACTIONS];
		int na = lesson_handle(l, &e, a);
		bool found = s[i].want_act < 0;

		for (int j = 0; j < na; j++) {
			found |= (int)a[j].act == s[i].want_act &&
				 (s[i].want_arg < 0 || a[j].arg == s[i].want_arg);
		}
		if (l->state != s[i].want || !found) {
			snprintf(d, sizeof(d), "step %d %s(%d): state %s (want %s), action %s %s", i,
				 lesson_ev_name(s[i].ev), s[i].arg, lesson_state_name(l->state),
				 lesson_state_name(s[i].want),
				 s[i].want_act < 0 ? "-" : lesson_act_name(s[i].want_act),
				 found ? "ok" : "missing");
			return check(false, name, d);
		}
	}
	snprintf(d, sizeof(d), "%d steps", n);
	return check(true, name, d);
}

static int lesson_tests(void)
{
	struct lesson l;
	int fail = 0;

	const struct step story[] = {
		{EV_CARD, 3, LS_IDLE, -1, -1},	/* ignored before a mode */
		{EV_MODE, LM_STORY, LS_SCAN, ACT_CAMERA_ON, -1},
		{EV_CARD, 3, LS_STORY, ACT_STORY_START, 3},
		{EV_STORY_DONE, 0, LS_FEEDBACK, ACT_FEEDBACK, 3},
		{EV_TIMEOUT, 0, LS_SCAN, ACT_TIMER, LESSON_SCAN_MS},
		{EV_CARD, 4, LS_STORY, ACT_CAMERA_OFF, -1},
		{EV_BUTTON, 0, LS_FEEDBACK, ACT_STORY_STOP, -1},
		{EV_TIMEOUT, 0, LS_SCAN, -1, -1},
		{EV_TIMEOUT, 0, LS_IDLE, ACT_SHOW_MENU, -1},
	};
	lesson_init(&l, 10, 1);
	fail += run_session("LESSON story", story, 9, &l);

	const struct step rep[] = {
		{EV_MODE, LM_REPEAT, LS_SCAN, -1, -1},
		{EV_CARD, 5, LS_PRESENT, ACT_SAY_WORD, 5},
		{EV_SPEECH_DONE, 0, LS_LISTEN, ACT_LISTEN_START, -1},
		{EV_VOICE, 85, LS_FEEDBACK, ACT_FEEDBACK, 3},
		{EV_TIMEOUT, 0, LS_SCAN, -1, -1},
		{EV_CARD, 6, LS_PRESENT, -1, -1},
		{EV_SPEECH_DONE, 0, LS_LISTEN, -1, -1},
		{EV_TIMEOUT, 0, LS_FEEDBACK, ACT_FEEDBACK, 0},
		{EV_MENU, 0, LS_IDLE, ACT_SHOW_MENU, -1},
	};
	lesson_init(&l, 10, 1);
	fail += run_session("LESSON repeat", rep, 9, &l);
	fail += check(l.correct[5] == 1 && l.correct[6] == 0 && l.seen[5] == 1, "LESSON progress",
		      "repeat: word 5 correct, word 6 not");

	lesson_init(&l, 10, 7);
	struct lesson_event e = {EV_MODE, LM_QUIZ, 0};
	struct lesson_action a[LESSON_MAX_ACTIONS];

	lesson_handle(&l, &e, a);
	int target = l.target, wrong = (target + 1) % 10;
	const struct step quiz[] = {
		{EV_SPEECH_DONE, 0, LS_SCAN, ACT_CAMERA_ON, -1},
		{EV_CARD, wrong, LS_FEEDBACK, ACT_FEEDBACK, 0},
		{EV_TIMEOUT, 0, LS_PRESENT, ACT_ASK_WORD, -1},
	};
	fail += run_session("LESSON quiz", quiz, 3, &l);
	(void)target;

	const struct step menu[] = {
		{EV_MODE, LM_STORY, LS_SCAN, -1, -1},
		{EV_CARD, 1, LS_STORY, -1, -1},
		{EV_MENU, 0, LS_IDLE, ACT_STORY_STOP, -1},
		{EV_BUTTON, 0, LS_SCAN, ACT_CAMERA_ON, -1},	/* button restarts the last mode */
	};
	lesson_init(&l, 10, 1);
	fail += run_session("LESSON menu", menu, 4, &l);

	const struct step cards[] = {
		{EV_BUTTON, 0, LS_SCAN, ACT_CAMERA_ON, -1},
		{EV_MODE, LM_REPEAT, LS_SCAN, ACT_TIMER, LESSON_SCAN_MS},
		{EV_CARD, 2, LS_PRESENT, ACT_SAY_WORD, 2},
		{EV_MENU, 0, LS_IDLE, ACT_SHOW_MENU, -1},
		{EV_BUTTON, 0, LS_SCAN, -1, -1},
		{EV_MODE, LM_QUIZ, LS_PRESENT, ACT_ASK_WORD, -1},
	};
	lesson_init(&l, 10, 1);
	fail += run_session("LESSON mode cards", cards, 6, &l);

	const struct step fails[] = {
		{EV_MODE, LM_STORY, LS_SCAN, -1, -1},
		{EV_CARD, 1, LS_STORY, ACT_STORY_START, 1},
		{EV_STORY_FAIL, 0, LS_IDLE, ACT_SHOW_MENU, -1},
	};
	lesson_init(&l, 10, 1);
	fail += run_session("LESSON story fails", fails, 3, &l);

	/* quiz: menu during the question, then a new one. The old prompt and the
	 * old timer must not move the new question; its own prompt does.
	 */
	lesson_init(&l, 10, 1);
	lesson_handle(&l, &(struct lesson_event){EV_MODE, LM_QUIZ, 0}, a);
	uint16_t old = l.step;

	lesson_handle(&l, &(struct lesson_event){EV_MENU, 0, 0}, a);
	lesson_handle(&l, &(struct lesson_event){EV_BUTTON, 0, 0}, a);
	bool ok = l.state == LS_PRESENT && l.step != old && old != 0;

	ok &= lesson_handle(&l, &(struct lesson_event){EV_SPEECH_DONE, 0, old}, a) == 0;
	ok &= lesson_handle(&l, &(struct lesson_event){EV_TIMEOUT, 0, old}, a) == 0;
	ok &= l.state == LS_PRESENT;
	lesson_handle(&l, &(struct lesson_event){EV_SPEECH_DONE, 0, l.step}, a);
	ok &= l.state == LS_SCAN;
	l.step = UINT16_MAX;	/* wraps past 0, which means "no step" */
	lesson_handle(&l, &(struct lesson_event){EV_MENU, 0, 0}, a);
	ok &= l.step == 1;
	fail += check(ok, "LESSON late events", "old prompt and timer ignored, own prompt handled");
	return fail;
}

/* ------------------------------------------------------------- screens */
struct count_target {
	uint32_t px, calls;
	struct gfx_rect box;	/* union of flushed areas */
};

static void count_flush(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
	struct count_target *c = ctx;

	(void)px;
	c->px += (uint32_t)(w * h);
	c->calls++;
	c->box = gfx_union(c->box, (struct gfx_rect){(int16_t)x, (int16_t)y, (int16_t)w,
						      (int16_t)h});
}

static int screen_tests(void)
{
	static struct gfx_scene sc;
	static struct scr_state st, prev;
	static uint16_t band[480 * 4];	/* small: speed does not matter here */
	static const int sizes[2][2] = {{480, 272}, {160, 80}};
	int fails = 0;
	char d[160];

	for (int z = 0; z < 2; z++) {
		int w = sizes[z][0], h = sizes[z][1];
		struct count_target ct = {0};
		struct gfx_target t = {(int16_t)w, (int16_t)h, band, sizeof(band) / 2, false,
				       count_flush, &ct};
		int bad = 0;

		/* every screen builds without overflow and renders the whole area */
		for (int k = 0; k < SCR__N; k++) {
			scr_init(&st, (enum scr_kind)k);
			snprintf(st.word, sizeof(st.word), "%s", k == SCR_CARD ? "purple" : "cat");
			snprintf(st.text, sizeof(st.text), "Great job!");
			st.stars = 2;
			st.level = 60;
			scr_build(&sc, &st, w, h);
			ct.px = 0;
			gfx_render(&t, &sc, (struct gfx_rect){0, 0, (int16_t)w, (int16_t)h});
			bad += sc.overflow || ct.px != (uint32_t)(w * h);
		}
		snprintf(d, sizeof(d), "%dx%d: %d screens built and drawn, %d bad", w, h, SCR__N,
			 bad);
		fails += check(bad == 0, z ? "UI_SCREENS_SMALL" : "UI_SCREENS", d);

		/* story page: sentences fill the page, the mark moves word by word and
		 * only the word boxes are redrawn, a long text turns the page
		 */
		static const char *const story[] = {
			"Once upon a time, there was a little cat named Tom.",
			"Tom liked to play in the garden with his red ball.",
			"One day, the ball rolled under a big green bush.",
			"Tom looked and looked, and then he saw a small bird.",
			"The bird helped Tom find the ball, and they became friends.",
			"After that day, Tom and the little bird played together in the big "
			"garden every morning, and they shared the red ball, the green bush and "
			"all the warm sunny days of the long happy summer.",
		};
		uint32_t max_px = 0, page_turns = 0, words = 0, mismatch = 0;

		scr_init(&st, SCR_STORY);
		snprintf(st.word, sizeof(st.word), "cat");
		for (unsigned i = 0; i < sizeof(story) / sizeof(story[0]); i++) {
			int base = scr_story_sentence(&st, story[i], w, h, NULL);
			int nw = 1;

			for (const char *p = story[i]; *p; p++) {
				nw += *p == ' ';
			}
			for (int k = 0; k < nw; k++) {
				prev = st;
				struct gfx_rect r = scr_story_mark(&st, base + k, w, h);
				struct gfx_rect r2 = scr_dirty(&prev, &st, w, h);

				words++;
				if (r.w == w && r.h == h) {
					page_turns++;
					continue;
				}
				/* scr_dirty must agree with what scr_story_mark returned */
				mismatch += r.x != r2.x || r.y != r2.y || r.w != r2.w || r.h != r2.h;
				scr_build(&sc, &st, w, h);
				ct.px = 0;
				gfx_render(&t, &sc, r);
				if (ct.px > max_px) {
					max_px = ct.px;
				}
			}
		}
		/* a step redraws at most two lines of text */
		uint32_t limit = (uint32_t)w * ((z ? 17 : 36) * 2 + 4);

		snprintf(d, sizeof(d),
			 "%dx%d: %u words, largest mark redraw %u px (limit %u), %u page turns, "
			 "%u dirty mismatches",
			 w, h, words, max_px, limit, page_turns, mismatch);
		fails += check(max_px > 0 && max_px <= limit && mismatch == 0 &&
				       (z == 0 || page_turns > 0),
			       z ? "UI_STORY_MARK_SMALL" : "UI_STORY_MARK", d);
	}
	return fails;
}

/* ---------------------------------------------------------------- vision */
static int test_find_word(const char *w)
{
	static const char *const words[] = {"cat", "dog", "red", "five"};

	for (int i = 0; i < 4; i++) {
		if (!strcmp(words[i], w)) {
			return i;
		}
	}
	return -1;
}

int selftest_vision_frames(int n, int *ok, int *wrong, int *missed, int *false_pos)
{
	static struct vision v;
	struct testframe_params p;
	struct vision_card cards[4];

	*ok = *wrong = *missed = *false_pos = 0;
	if (vision_init(&v, 320, 240, test_find_word) < 0) {
		return -1;
	}
	for (int k = 0; k < n; k++) {
		testframe_params_k(&p, k, 320, 240);
		const char *want = testframe_draw(vision_image(&v), 320, 240, &p);
		int got = vision_decode(&v, cards, 4);

		if (!*want) {
			*false_pos += got > 0;
		} else if (got == 0) {
			(*missed)++;
		} else if (!strcmp(cards[0].text, want)) {
			(*ok)++;
		} else {
			(*wrong)++;
		}
	}
	vision_free(&v);
	return 0;
}

static int vision_tests(void)
{
	struct vision_card c, out;
	struct vision_track t;
	int fails = 0, bad = 0;
	char d[160];

	vision_parse("W:cat", -1, test_find_word, &c);
	bad += c.kind != VK_WORD || c.index != 0;
	vision_parse("W:five", -1, test_find_word, &c);
	bad += c.kind != VK_WORD || c.index != 3;
	vision_parse("M:quiz", -1, test_find_word, &c);
	bad += c.kind != VK_MODE || c.index != 3;
	vision_parse("M:menu", -1, test_find_word, &c);
	bad += c.kind != VK_MENU;
	vision_parse("W:zebra42", -1, test_find_word, &c);
	bad += c.kind != VK_UNKNOWN;
	vision_parse("W:c\x01t", 4, test_find_word, &c);
	bad += c.kind != VK_UNKNOWN;
	vision_parse("http://x", -1, test_find_word, &c);
	bad += c.kind != VK_UNKNOWN;
	snprintf(d, sizeof(d), "7 payloads (words, modes, menu, unknown, control bytes), %d wrong",
		 bad);
	fails += check(bad == 0, "VISION_PARSE", d);

	/* tracker: frames at 100 ms; cat read at 0,1,2 -> one report at 1;
	 * away 1.0 s -> no new report; away 2.0 s -> report again at 36; dog
	 * read at 37 and 39 (one frame missed in between) -> report at 39
	 */
	struct vision_card cat, dog;
	int reports = 0, at[4] = {0};
	static const char seq[] = "ccc..........cc....................ccd.dd";

	vision_parse("W:cat", -1, test_find_word, &cat);
	vision_parse("W:dog", -1, test_find_word, &dog);
	vision_track_init(&t);
	for (int i = 0; seq[i]; i++) {
		const struct vision_card *f = seq[i] == 'c' ? &cat : seq[i] == 'd' ? &dog : NULL;

		if (vision_track_feed(&t, f, (uint32_t)i * 100, &out)) {
			if (reports < 4) {
				at[reports] = i;
			}
			reports++;
		}
	}
	bad = !(reports == 3 && at[0] == 1 && at[1] == 36 && at[2] == 39);
	snprintf(d, sizeof(d), "%d reports at frames %d,%d,%d (want 3 at 1,36,39)", reports, at[0],
		 at[1], at[2]);
	fails += check(!bad, "VISION_TRACK", d);

	/* camera off and on with the cat still in view: no new report until it
	 * has been away for 1.5 s of camera time
	 */
	reports = 0;
	vision_track_init(&t);
	for (uint32_t ms = 0; ms <= 100; ms += 100) {
		reports += vision_track_feed(&t, &cat, ms, &out);
	}
	vision_track_resume(&t, 60000);
	for (uint32_t ms = 60000; ms < 61000; ms += 100) {
		reports += vision_track_feed(&t, &cat, ms, &out);
	}
	int held = reports;

	for (uint32_t ms = 61000; ms < 63000; ms += 100) {
		reports += vision_track_feed(&t, NULL, ms, &out);
	}
	for (uint32_t ms = 63000; ms < 63200; ms += 100) {
		reports += vision_track_feed(&t, &cat, ms, &out);
	}
	snprintf(d, sizeof(d), "card left in view over a camera pause: %d report (want 1), "
		 "shown again: %d (want 2)", held, reports);
	fails += check(held == 1 && reports == 2, "VISION_RESUME", d);

	/* slow frames (board log 2026-12-19): three misses in a row span more
	 * than VISION_GONE_MS between two reads, yet the card never left
	 */
	static const uint16_t slow_ms[] = {0, 350, 730, 1110, 1530, 1950, 2330, 2710};
	static const bool slow_seen[] = {true, true, false, false, false, true, true, true};

	reports = 0;
	vision_track_init(&t);
	for (int i = 0; i < (int)(sizeof(slow_ms) / sizeof(slow_ms[0])); i++) {
		reports += vision_track_feed(&t, slow_seen[i] ? &cat : NULL, slow_ms[i], &out);
	}
	snprintf(d, sizeof(d), "three slow frames missed, card still there: %d report (want 1)",
		 reports);
	fails += check(reports == 1, "VISION_SLOW", d);

	int ok, wrong, missed, fp;

	if (selftest_vision_frames(64, &ok, &wrong, &missed, &fp) < 0) {
		return fails + check(false, "VISION_FRAMES", "out of memory");
	}
	int cardn = 64 - 64 / 8;

	/* Regression floor, not R-C05: quirc reads ~79 % of these single frames
	 * (README); the tracker needs two reads within 400 ms. Nothing may be
	 * read wrong, and no card may appear in an empty frame.
	 */
	snprintf(d, sizeof(d), "64 synthetic QVGA frames: %d/%d read (floor 70 %%), %d wrong, "
			       "%d missed, %d false",
		 ok, cardn, wrong, missed, fp);
	fails += check(ok * 100 >= cardn * 70 && wrong == 0 && fp == 0, "VISION_FRAMES", d);
	return fails;
}

/* ----------------------------------------------------------------- audio */
static uint32_t rnd_state = 12345;

static int rnd(int amp)	/* uniform -amp..amp */
{
	rnd_state ^= rnd_state << 13;
	rnd_state ^= rnd_state >> 17;
	rnd_state ^= rnd_state << 5;
	return (int)(rnd_state % (uint32_t)(2 * amp + 1)) - amp;
}

/* Speech-like test signal: voiced bursts (150 Hz harmonics, syllable
 * envelope) of amp over background noise.
 */
static void speechlike(int16_t *pcm, int n, int amp, int noise, uint32_t *ph)
{
	for (int i = 0; i < n; i++) {
		float t = (float)(*ph)++ / AUDIO_RATE;
		float env = 0.5f + 0.5f * sinf(6.2831853f * 4.0f * t);
		float v = 0;

		for (int h = 1; h <= 4; h++) {
			v += sinf(6.2831853f * 150.0f * h * t) / h;
		}
		pcm[i] = (int16_t)(amp * env * v / 2.1f + rnd(noise));
	}
}

static int audio_tests(void)
{
	/* test buffers from the heap (PSRAM on the board, see CMakeLists.txt) */
	int16_t *a = malloc(4000 * 2), *b = malloc(4000 * 2);
	uint8_t *enc = malloc(2000);
	struct adpcm_state st = {0, 0};

	if (!a || !b || !enc) {
		free(a);
		free(b);
		free(enc);
		return check(false, "AUDIO", "out of memory");
	}
	char d[160];
	int fails = 0;
	uint32_t ph = 0;

	/* ADPCM: sine at -12 dBFS and speech-like signal; SNR >= 25 dB */
	audio_tone(a, 2000, 440, 8192, &ph);
	ph = 0;
	speechlike(&a[2000], 2000, 9000, 300, &ph);
	adpcm_encode(&st, a, 4000, enc);
	st = (struct adpcm_state){0, 0};
	adpcm_decode(&st, enc, 2000, b);
	double sig = 0, err = 0;

	for (int i = 200; i < 4000; i++) {	/* after the step adapts */
		sig += (double)a[i] * a[i];
		err += (double)(a[i] - b[i]) * (a[i] - b[i]);
	}
	double snr = 10 * log10(sig / (err + 1));

	snprintf(d, sizeof(d), "4000 samples (tone + voiced), SNR %.1f dB (>= 25), 4:1", snr);
	fails += check(snr >= 25, "AUDIO_ADPCM", d);

	/* WAV header round trip, levels */
	uint8_t h[44];
	struct wav_info w;

	wav_header_pcm16(h, AUDIO_RATE, 1234);
	uint8_t bad_wav[64] = {0};

	/* a chunk size that wraps the offset used to loop forever */
	memcpy(bad_wav, h, 12);
	memcpy(bad_wav + 12, "LIST\xf8\xff\xff\xff", 8);
	int ok = wav_parse(bad_wav, sizeof(bad_wav), &w) == -1;

	ok = ok && wav_parse(h, sizeof(h), &w) == 0 && w.format == 1 && w.rate == 16000 &&
		 w.bits == 16 && w.channels == 1 && w.data_off == 44 && w.data_len == 2468;
	ph = 0;
	audio_tone(a, 1600, 1000, 16384, &ph);	/* -6 dBFS peak = -9 dBFS RMS */
	int cdb = audio_rms_cdb(a, 1600);
	memset(b, 0, 4000 * 2);
	int quiet = audio_rms_cdb(b, 1600);

	ok = ok && cdb > -930 && cdb < -870 && quiet == -9600 && audio_meter(cdb) > 90 &&
	     audio_meter(-7000) == 0;
	snprintf(d, sizeof(d), "header round trip, broken chunk refused; 1 kHz at -6 dBFS peak = %d.%02d dBFS RMS",
		 cdb / 100, abs(cdb % 100));
	fails += check(ok, "AUDIO_WAV_LEVEL", d);

	/* gain ramp: no step larger than the signal could make on its own */
	struct audio_gain g;
	int jump = 0;

	for (int i = 0; i < 800; i++) {
		a[i] = 20000;
	}
	audio_gain_init(&g, 0);
	audio_gain_set(&g, 100, 20);
	audio_gain_apply(&g, a, 800);	/* 50 ms: ramp is 20 ms = 320 samples */
	for (int i = 1; i < 800; i++) {
		jump = MAX_I(jump, abs(a[i] - a[i - 1]));
	}
	snprintf(d, sizeof(d), "0 -> 100 %% in 20 ms on a DC level: largest step %d (<= 100), end %d",
		 jump, a[799]);
	fails += check(jump <= 100 && a[799] >= 19990, "AUDIO_RAMP", d);

	/* x2 resamplers of the codec path, in uneven blocks (the state must
	 * carry over): 1 kHz up and down again keeps its level, and 10 kHz at
	 * 32 kHz (what would fold to 6 kHz) is removed
	 */
	struct audio_resamp up = {0}, down = {0};
	static const int part[4] = {160, 1, 333, 506};
	int at = 0;

	ph = 0;
	audio_tone(a, 1000, 1000, 16384, &ph);
	for (int i = 0; i < 4; i++) {
		audio_up2(&up, &a[at], part[i], &b[2 * at]);
		at += part[i];
	}
	at = 0;
	for (int i = 0; i < 4; i++) {
		audio_down2(&down, &b[2 * at], part[i], &a[2000 + at]);
		at += part[i];
	}
	sig = err = 0;
	for (int i = 100; i < 1000; i++) {	/* delay: 23 samples of 16 kHz in all */
		double e = a[2000 + i] - a[i - 23];

		sig += (double)a[i] * a[i];
		err += e * e;
	}
	snr = 10 * log10(sig / (err + 1));
	ph = 0;
	audio_tone(b, 2000, 5000, 16384, &ph);	/* 5 kHz at 16 kHz = 10 kHz at 32 kHz */
	memset(&down, 0, sizeof(down));
	audio_down2(&down, b, 1000, a);
	int alias = audio_rms_cdb(&a[100], 900);

	snprintf(d, sizeof(d), "16 -> 32 -> 16 kHz SNR %.1f dB (>= 55), 10 kHz alias %d dBFS (<= -70)",
		 snr, alias / 100);
	fails += check(snr >= 55 && alias <= -7000, "AUDIO_RESAMPLE", d);

	/* microphone high-pass: hum goes, a low voice (200 Hz) and 1 kHz stay */
	static const int hz[3] = {50, 200, 1000};
	int lv[3];

	for (int i = 0; i < 3; i++) {
		struct audio_hpf hp = {0};

		ph = 0;
		audio_tone(a, 4000, hz[i], 16384, &ph);	/* -9 dBFS RMS */
		audio_highpass(&hp, a, 1500);
		audio_highpass(&hp, &a[1500], 2500);
		lv[i] = audio_rms_cdb(&a[2400], 1600);
	}
	snprintf(d, sizeof(d), "tones at -9 dBFS: 50 Hz -> %d, 200 Hz -> %d, 1 kHz -> %d dBFS",
		 lv[0] / 100, lv[1] / 100, lv[2] / 100);
	fails += check(lv[0] < -4300 && lv[1] > -1100 && lv[2] > -920, "AUDIO_HIGHPASS", d);

	/* noise suppressor at 9 dB: steady noise falls by about that much, a tone
	 * that starts later keeps its level
	 */
	struct denoise *nr = malloc(sizeof(*nr));

	if (nr) {
		uint32_t seed = 1;
		int in, out[2];

		denoise_init(nr, 9);
		for (int pass = 0; pass < 2; pass++) {
			ph = 0;
			audio_tone(a, 4000, 1000, pass ? 3000 : 0, &ph);
			for (int i = 0; i < 4000; i++) {
				seed = seed * 1103515245u + 12345u;
				b[i] = a[i] = (int16_t)(a[i] + (int)((seed >> 16) % 121) - 60);
			}
			for (int i = 0; i < 4000; i += NR_HOP) {
				denoise_step(nr, &a[i]);
			}
			in = audio_rms_cdb(&b[2400], 1600);
			out[pass] = audio_rms_cdb(&a[2400], 1600) - in;
		}
		snprintf(d, sizeof(d), "9 dB: steady noise %d.%d dB, later tone %d.%02d dB", out[0] / 100,
			 abs(out[0] % 100) / 10, out[1] / 100, abs(out[1] % 100));
		fails += check(out[0] < -750 && out[0] > -950 && out[1] > -50 && out[1] < 50,
			       "AUDIO_DENOISE", d);
		free(nr);
	}
	free(a);
	free(b);
	free(enc);
	return fails;
}

static int vad_tests(void)
{
	static int16_t f[VAD_FRAME];
	struct vad v;
	char d[200];
	int hits = 0, false_starts = 0, len_err_max = 0, fails = 0;
	uint32_t ph = 0;

	/* 10 tries: 1 s noise, 0.4..1.3 s "speech", 1 s noise; noise level and
	 * loudness vary per try. Detected start and end within 200 ms.
	 */
	for (int k = 0; k < 10; k++) {
		int noise = 30 + k * 25;	/* about -60..-48 dBFS */
		int amp = 2500 + k * 900;	/* about -26..-17 dBFS */
		int speech_ms = 400 + k * 100;
		int frames = (2000 + speech_ms) / 20, start = 50, end = 50 + speech_ms / 20;
		int got_start = -1, got_end = -1;

		vad_init(&v);
		for (int i = 0; i < frames + 40; i++) {
			if (i >= start && i < end) {
				speechlike(f, VAD_FRAME, amp, noise, &ph);
			} else {
				for (int j = 0; j < VAD_FRAME; j++) {
					f[j] = (int16_t)rnd(noise);
				}
			}
			enum vad_event e = vad_feed(&v, f);

			if (e == VAD_START && got_start < 0) {
				got_start = i;
			} else if (e == VAD_END && got_end < 0) {
				got_end = i;
			}
		}
		false_starts += got_start >= 0 && got_start < start;
		/* start is reported VAD_START_MS late, end VAD_HANG_MS late */
		int s_err = abs((got_start - start) * 20 - VAD_START_MS);
		int e_err = abs((got_end - end) * 20 - VAD_HANG_MS);

		if (got_start >= 0 && got_end > got_start && s_err <= 200 && e_err <= 200) {
			hits++;
		}
		len_err_max = MAX_I(len_err_max, abs(v.utt_ms - speech_ms));
	}
	/* a 60 ms click must not count as speech */
	vad_init(&v);
	int drops = 0, ends = 0;

	for (int i = 0; i < 100; i++) {
		for (int j = 0; j < VAD_FRAME; j++) {
			f[j] = (int16_t)(i >= 50 && i < 53 ? rnd(12000) : rnd(40));
		}
		enum vad_event e = vad_feed(&v, f);

		drops += e == VAD_DROP;
		ends += e == VAD_END;
	}
	snprintf(d, sizeof(d), "%d/10 utterances found (start/end within 200 ms), %d false starts, "
			       "length error max %d ms; click: %d ends",
		 hits, false_starts, len_err_max, ends);
	fails += check(hits >= 9 && false_starts == 0 && ends == 0, "VAD", d);
	return fails;
}

/* in-memory voice pack for the TTS test */
#define MEM_PACK_SIZE (16 + 24 * 4 + 4 * 4 + 4 * 2400)
static uint8_t *mem_pack;
static int mem_read(void *ctx, uint32_t off, void *buf, uint32_t n)
{
	(void)ctx;
	if (off >= MEM_PACK_SIZE) {
		return 0;
	}
	n = off + n > MEM_PACK_SIZE ? (uint32_t)MEM_PACK_SIZE - off : n;
	memcpy(buf, &mem_pack[off], n);
	return (int)n;
}

static int tts_events[16], tts_event_at[16], tts_n_ev;
static uint32_t tts_pos;
static void tts_on_word(void *ctx, int word, uint32_t sample)
{
	(void)ctx;
	if (tts_n_ev < 16) {
		tts_events[tts_n_ev] = word;
		tts_event_at[tts_n_ev++] = (int)sample;
	}
}

static int tts_tests(void)
{
	/* pack of 4 words (sorted), each a 1200..2400-sample tone */
	static const char *const words[4] = {"a", "cat", "little", "there"};
	static int16_t out[256];
	static struct vpk pack;
	int16_t *pcm = malloc(2400 * 2);

	mem_pack = malloc(MEM_PACK_SIZE);
	if (!pcm || !mem_pack) {
		free(pcm);
		free(mem_pack);
		return check(false, "TTS", "out of memory");
	}
	struct adpcm_state st;
	uint32_t off = 16 + 24 * 4, ph = 0;
	char d[200];
	int fails = 0;

	memcpy(mem_pack, "VPK1", 4);
	uint32_t hdr[3] = {4, AUDIO_RATE, 16};

	memcpy(&mem_pack[4], hdr, 12);
	for (int i = 0; i < 4; i++) {
		uint32_t ns = 1200 + 400 * (uint32_t)i;
		uint8_t *e = &mem_pack[16 + 24 * i];

		memset(e, 0, 16);
		strcpy((char *)e, words[i]);
		memcpy(e + 16, &off, 4);
		memcpy(e + 20, &ns, 4);
		audio_tone(pcm, (int)ns, 300 + 100 * i, 8000, &ph);
		memset(&mem_pack[off], 0, 4);
		st = (struct adpcm_state){0, 0};
		adpcm_encode(&st, pcm, (int)ns, &mem_pack[off + 4]);
		off += 4 + ns / 2;
	}
	struct vpk_io io = {NULL, mem_read};
	int rc = vpk_open(&pack, &io);
	static struct tts t;
	const char *text = "There was a little, \"cat\" named Tom.";
	/* words: There was a little, "cat" named Tom. -> 7 screen words */
	uint32_t want_ms = tts_length_ms(&pack, text);

	tts_n_ev = 0;
	tts_pos = 0;
	tts_begin(&t, &pack, text, tts_on_word, NULL);
	int got;

	while ((got = tts_read(&t, out, 256)) > 0) {
		tts_pos += (uint32_t)got;
	}
	uint32_t ms = tts_pos * 1000 / AUDIO_RATE;
	bool order = tts_n_ev == 7;

	for (int i = 0; i < tts_n_ev; i++) {
		order = order && tts_events[i] == i && (i == 0 || tts_event_at[i] > tts_event_at[i - 1]);
	}
	/* word 3 ("little,") starts after There (2400 samples) + gap, was
	 * (missing: 150 ms + gap), a (1200) + gap; gap = TTS_GAP_MS
	 */
	int at3 = 2400 + 1200 + (TTS_MISSING_MS + 3 * TTS_GAP_MS) * 16;

	snprintf(d, sizeof(d),
		 "pack %d (4 words); \"%s\": %d word events in order, spoken %d, missing %d, "
		 "%u ms (estimate %u), word 3 at sample %d (want %d)",
		 rc, text, tts_n_ev, t.st.spoken, t.st.missing, ms, want_ms,
		 tts_n_ev > 3 ? tts_event_at[3] : -1, at3);
	fails += check(rc == 0 && order && t.st.spoken == 4 && t.st.missing == 3 &&
			       (ms + 1 >= want_ms && ms <= want_ms + 1) &&
			       tts_n_ev > 3 && tts_event_at[3] == at3,
		       "TTS_JOIN", d);
	char key[VPK_WORD_MAX];
	int pause, bad = 0;

	bad += tts_key("\"Hello,", 7, key, &pause) != 5 || strcmp(key, "hello") ||
	       pause != TTS_COMMA_MS;
	bad += tts_key("it's", 4, key, &pause) != 4 || strcmp(key, "it's");
	bad += tts_key("Tom!\"", 5, key, &pause) != 3 || pause != TTS_STOP_MS;
	bad += tts_key("--", 2, key, &pause) != 0;
	snprintf(d, sizeof(d), "4 tokens (quotes, apostrophe, !, dashes), %d wrong", bad);
	fails += check(bad == 0, "TTS_KEYS", d);
	vpk_close(&pack);

	/* variants: clause, word inside / at the end or alone; lengths tell which.
	 * fnv1a("great job") = 972cd96d
	 */
	static const char *const names[] = {"#972cd96d", "cat", "cat."};
	static const struct {
		const char *text;
		int ms, words, missing;
	} vt[] = {
		{"cat", 30 + TTS_GAP_MS, 1, 0},
		{"Cat!", 30 + TTS_STOP_MS, 1, 0},
		{"cat cat.", 20 + TTS_GAP_MS + 30 + TTS_STOP_MS, 2, 0},
		{"Great job! * *", 10 + TTS_STOP_MS + 2 * TTS_GAP_MS, 4, 0},
		{"cat, great job", 30 + TTS_COMMA_MS + 10 + TTS_GAP_MS, 3, 0},
		{"cat great job", 20 + 2 * TTS_MISSING_MS + 3 * TTS_GAP_MS, 3, 2},
	};

	off = 16 + 24 * 3;
	hdr[0] = 3;
	memcpy(&mem_pack[4], hdr, 12);
	for (int i = 0; i < 3; i++) {
		uint32_t ns = 160 * (uint32_t)(i + 1);
		uint8_t *e = &mem_pack[16 + 24 * i];

		memset(e, 0, 16);
		strcpy((char *)e, names[i]);
		memcpy(e + 16, &off, 4);
		memcpy(e + 20, &ns, 4);
		memset(&mem_pack[off], 0, 4 + ns / 2);
		off += 4 + ns / 2;
	}
	bad = vpk_open(&pack, &io) != 0;
	for (int i = 0; i < (int)(sizeof(vt) / sizeof(vt[0])) && !bad; i++) {
		uint32_t n = 0;

		tts_n_ev = 0;
		tts_begin(&t, &pack, vt[i].text, tts_on_word, NULL);
		while ((got = tts_read(&t, out, 256)) > 0) {
			n += (uint32_t)got;
		}
		bad += n != (uint32_t)vt[i].ms * 16 || t.st.words != vt[i].words ||
		       t.st.missing != vt[i].missing || tts_n_ev != vt[i].words ||
		       tts_length_ms(&pack, vt[i].text) != (uint32_t)vt[i].ms;
	}
	snprintf(d, sizeof(d), "6 texts (clause, word inside, at the end, alone), %d wrong", bad);
	fails += check(bad == 0, "TTS_VARIANTS", d);
	vpk_close(&pack);
	free(pcm);
	free(mem_pack);
	return fails;
}

static const char *prog_word(int i)
{
	static const char *const w[] = {"cat", "dog", "red", "five"};

	return w[i];
}

static int prog_find(const char *w)
{
	return test_find_word(w);
}

static int prog_find_shifted(const char *w)	/* the card list changed */
{
	return !strcmp(w, "dog") ? 0 : !strcmp(w, "five") ? 3 : -1;
}

static int progress_tests(void)
{
	static struct lesson a, b;
	static uint8_t buf[PROGRESS_MAX_BYTES];
	uint32_t saves = 7, saves2 = 0;
	char d[160];

	lesson_init(&a, 4, 1);
	a.seen[0] = 5;
	a.correct[0] = 3;
	a.seen[3] = 300;
	a.correct[3] = 299;
	a.stars = 42;
	int n = progress_save(&a, prog_word, &saves, buf, sizeof(buf));

	lesson_init(&b, 4, 2);
	int r = progress_load(&b, prog_find, &saves2, buf, (size_t)n);
	bool same = r == 2 && b.stars == 42 && b.seen[0] == 5 && b.correct[0] == 3 &&
		    b.seen[3] == 300 && b.correct[3] == 299 && b.seen[1] == 0 && saves2 == 8;
	/* list changed: "cat" gone, "dog" now first */
	lesson_init(&b, 4, 2);
	int r2 = progress_load(&b, prog_find_shifted, &saves2, buf, (size_t)n);
	/* one flipped bit must be caught */
	buf[20] ^= 4;
	int r3 = progress_load(&b, prog_find, &saves2, buf, (size_t)n);
	int r4 = progress_load(&b, prog_find, &saves2, buf, 10);

	snprintf(d, sizeof(d), "%d bytes; round trip %s; card list changed: %d restored; bit "
			       "flip -> %d, short file -> %d",
		 n, same ? "same" : "DIFFERENT", r2, r3, r4);
	return check(n == 16 + 2 * 20 + 4 && same && r2 == 1 && b.seen[3] == 300 && r3 == -2 &&
			     r4 == -1,
		     "PROGRESS", d);
}

static int io_tests(void)
{
	struct button bt;
	char d[200];
	int fails = 0, ev_short = 0, ev_long = 0, downs = 0, ups = 0;
	/* 10 ms samples: bounce, short press 200 ms, gap, long press 2 s */
	static const struct {
		int from, to;
		bool level;
	} seq[] = {
		{0, 100, false},   {100, 102, true},  {102, 104, false}, {104, 106, true},
		{106, 108, false}, /* 8 ms bounce: no press */
		{200, 400, true},  {400, 403, false}, {403, 405, true},  {405, 600, false},
		{600, 2700, true}, {2700, 3000, false},
	};

	button_init(&bt);
	for (int t = 0; t < 3000; t += 2) {
		bool lv = false;

		for (unsigned k = 0; k < sizeof(seq) / sizeof(seq[0]); k++) {
			if (t >= seq[k].from && t < seq[k].to) {
				lv = seq[k].level;
			}
		}
		int e = button_feed(&bt, lv, (uint32_t)t);

		downs += !!(e & BTN_DOWN);
		ups += !!(e & BTN_UP);
		ev_short += !!(e & BTN_SHORT);
		ev_long += !!(e & BTN_LONG);
	}
	snprintf(d, sizeof(d), "bounce, short press with a 3 ms glitch, 2.1 s hold: %d down, %d up, "
			       "%d short, %d long (want 2/2/1/1)",
		 downs, ups, ev_short, ev_long);
	fails += check(downs == 2 && ups == 2 && ev_short == 1 && ev_long == 1, "BUTTON", d);

	struct rgb8 px[8];
	int over = 0;

	for (int e = 0; e < LED__N; e++) {
		for (uint32_t t = 0; t < 5000; t += 37) {
			int sum = 0;

			leds_render((enum led_effect)e, t, 100, px, 8);
			for (int i = 0; i < 8; i++) {
				sum += px[i].r + px[i].g + px[i].b;
			}
			over += sum > LED_MAX_SUM;
		}
	}
	snprintf(d, sizeof(d), "%d effects x 136 frames x 8 LEDs: %d frames over the current limit",
		 LED__N, over);
	fails += check(over == 0, "LEDS", d);

	struct battery bat;
	static const int pct[] = {80, 16, 15, 17, 19, 14, 5, 7, 9, 30};
	static const enum bat_state want[] = {BAT_NORMAL, BAT_NORMAL,	BAT_LOW, BAT_LOW, BAT_NORMAL,
					      BAT_LOW,	  BAT_CRITICAL, BAT_CRITICAL, BAT_LOW,
					      BAT_NORMAL};
	int bad = 0, changes = 0;

	battery_init(&bat);
	for (int i = 0; i < 10; i++) {
		changes += battery_update(&bat, pct[i], false);
		bad += bat.state != want[i];
	}
	battery_update(&bat, 3, true);
	bad += bat.state != BAT_NORMAL;
	uint32_t cues_ms = 0;

	for (int c = 0; c < CUE__N; c++) {
		cues_ms += cue_length_ms((enum cue)c);
	}
	snprintf(d, sizeof(d), "10 readings with hysteresis + charging: %d wrong states, %d changes; "
			       "%d cues, %u ms in all",
		 bad, changes, CUE__N, cues_ms);
	fails += check(bad == 0 && cues_ms > 0, "BATTERY_CUES", d);
	return fails;
}

static bool hex_is(const uint8_t *d, int n, const char *hex)
{
	char h[3];

	for (int i = 0; i < n; i++) {
		snprintf(h, sizeof(h), "%02x", d[i]);
		if (memcmp(h, hex + 2 * i, 2) != 0) {
			return false;
		}
	}
	return true;
}

/* Talk link: WebSocket handshake and frames (RFC 6455 vectors), the talk
 * messages and the JSON lookups (talk.h, ws.h).
 */
/* Audio Manager (audio_mgr.c): prebuffer, time-out, what is heard, mouth
 * levels of sines at known RMS fed in odd chunks, end reasons.
 */
static int amgr_tests(void)
{
	static int16_t pcm[AMGR_WIN_SAMPLES * 8];
	static const int rms_db[8] = {-90, -50, -40, -30, -20, -12, -40, -60};
	static const unsigned want[8] = {0, 0, 1, 2, 3, 3, 1, 0};
	struct amgr m;
	int n = 0, ok = 0;
	char d[160], where[48] = "";

#define AMGR_EXPECT(cond, what)                                                               \
	do {                                                                                  \
		n++;                                                                          \
		if (cond) {                                                                   \
			ok++;                                                                 \
		} else if (!where[0]) {                                                       \
			snprintf(where, sizeof(where), "%s", what);                           \
		}                                                                             \
	} while (0)

	amgr_init(&m);
	AMGR_EXPECT(m.state == AMGR_IDLE && !amgr_ready(&m, 99, 0), "idle is never ready");
	amgr_start(&m, 7, 1000);
	AMGR_EXPECT(m.state == AMGR_BUFFERING && m.turn == 7, "start");
	AMGR_EXPECT(!amgr_ready(&m, AMGR_PREBUFFER - 1, 1100) &&
		    amgr_ready(&m, AMGR_PREBUFFER, 1100), "prebuffer 200 ms");
	AMGR_EXPECT(!amgr_ready(&m, 0, 1000 + AMGR_PREBUFFER_MS - 1) &&
		    amgr_ready(&m, 0, 1000 + AMGR_PREBUFFER_MS), "or 300 ms");
	amgr_playing(&m);
	AMGR_EXPECT(m.state == AMGR_PLAYING && !amgr_ready(&m, 99, 9999), "playing");

	/* what is heard: the I2S queue first */
	AMGR_EXPECT(amgr_heard_ms(&m) == 0, "nothing heard");
	for (unsigned i = 0; i < 8; i++) {
		double a = 32768.0 * pow(10.0, rms_db[i] / 20.0) * sqrt(2.0);

		for (int k = 0; k < AMGR_WIN_SAMPLES; k++) {
			double v = a * sin(2 * 3.14159265358979 * 440.0 * k / AMGR_RATE);

			pcm[i * AMGR_WIN_SAMPLES + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		}
	}
	/* in chunks that straddle the 40 ms windows */
	for (int at = 0, step = 97; at < AMGR_WIN_SAMPLES * 8; at += step) {
		amgr_played(&m, pcm + at, at + step > AMGR_WIN_SAMPLES * 8 ? AMGR_WIN_SAMPLES * 8 - at
									     : step);
	}
	AMGR_EXPECT(amgr_heard_ms(&m) == 8 * AMGR_WIN_MS - AMGR_LAG_MS, "heard = played - lag");
	unsigned got[8], right = 0;

	for (unsigned i = 0; i < 8; i++) {
		got[i] = amgr_mouth_at(&m, (int32_t)(i * AMGR_WIN_MS + AMGR_WIN_MS / 2));
		right += got[i] == want[i];
	}
	AMGR_EXPECT(right == 8, "mouth levels of the sines");
	AMGR_EXPECT(amgr_mouth_at(&m, 8 * AMGR_WIN_MS) == 0 && amgr_mouth_at(&m, -5) == 0,
		    "nothing beyond what was played");
	AMGR_EXPECT(m.mouths[0] == 3 && m.mouths[1] == 2 && m.mouths[2] == 1 && m.mouths[3] == 2,
		    "mouth counts");
	/* 3 s more of silence: the first windows are forgotten, not wrong */
	memset(pcm, 0, sizeof(pcm));
	for (int i = 0; i < 10; i++) {
		amgr_played(&m, pcm, AMGR_WIN_SAMPLES * 8);
	}
	AMGR_EXPECT(amgr_mouth_at(&m, 4 * AMGR_WIN_MS) == 0, "old windows forgotten");

	/* time-out: only without audio and before the end */
	amgr_data(&m, 5000);
	AMGR_EXPECT(!amgr_timed_out(&m, 5000 + AMGR_WAIT_MS) &&
		    amgr_timed_out(&m, 5001 + AMGR_WAIT_MS) && m.ended, "time-out after 3 s");
	AMGR_EXPECT(amgr_finish(&m, 0) == AMGR_ERROR && m.state == AMGR_IDLE, "time-out is an error");
	amgr_start(&m, 8, 0);
	amgr_end(&m);
	AMGR_EXPECT(!amgr_timed_out(&m, 99999) && amgr_ready(&m, 0, 1), "ended: no time-out, ready");
	AMGR_EXPECT(amgr_finish(&m, 0) == AMGR_DONE, "done");
	amgr_start(&m, 9, 0);
	AMGR_EXPECT(amgr_finish(&m, -ECANCELED) == AMGR_STOPPED, "stopped");
	amgr_start(&m, 10, 0);
	amgr_overflow(&m);
	AMGR_EXPECT(amgr_finish(&m, 0) == AMGR_OVERFLOW, "overflow");
	amgr_start(&m, 11, 0);
	AMGR_EXPECT(amgr_finish(&m, -EIO) == AMGR_ERROR &&
		    !strcmp(amgr_reason_names[AMGR_STOPPED], "stopped"), "stream error");
#undef AMGR_EXPECT

	snprintf(d, sizeof(d), "%d/%d checks, mouths %u%u%u%u%u%u%u%u (want 00123310)%s%s", ok, n,
		 got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7],
		 where[0] ? ", first wrong: " : "", where);
	return check(ok == n, "AMGR", d);
}

/* The face of the Lesson Manager (lesson_face.c): every emotion is one the
 * talk link knows (so a clip exists for it), stars rise with the mood, and a
 * real lesson run (repeat mode, 3 stars) shows the expected faces in order.
 */
static int lesson_face_tests(void)
{
	int n = 0, ok = 0;
	char d[160], where[64] = "";
	char seen[160] = "";

#define LF_EXPECT(cond, what)                                                                 	do {                                                                                  		n++;                                                                          		if (cond) {                                                                   			ok++;                                                                 		} else if (!where[0]) {                                                       			snprintf(where, sizeof(where), "%s", what);                           		}                                                                             	} while (0)

	for (int act = 0; act < ACT__N; act++) {
		for (int arg = -1; arg <= 4; arg++) {
			struct lesson_action a = {(enum lesson_act)act, arg};
			struct lesson_face f = lesson_face_of(&a);

			LF_EXPECT(!f.emotion || (talk_emotion_id(f.emotion) >= 0 && f.intensity <= 100),
				  lesson_act_name((enum lesson_act)act));
		}
	}
	struct lesson_action fb[4];
	struct lesson_face ff[4];

	for (int s = 0; s < 4; s++) {
		fb[s] = (struct lesson_action){ACT_FEEDBACK, s};
		ff[s] = lesson_face_of(&fb[s]);
	}
	LF_EXPECT(!strcmp(ff[0].emotion, "sad") && !strcmp(ff[3].emotion, "cheer"),
		  "0 stars sad, 3 cheer");
	LF_EXPECT(ff[1].intensity < ff[2].intensity, "more stars, stronger");
	struct lesson_action timer = {ACT_TIMER, 2000}, cam_off = {ACT_CAMERA_OFF, 0},
			     card = {ACT_SHOW_CARD, 3};

	LF_EXPECT(!lesson_face_of(&timer).emotion && !lesson_face_of(&cam_off).emotion &&
		  !lesson_face_of(&card).emotion, "timer, camera_off, show_card keep the face");

	/* repeat mode: mode -> card -> spoken -> voice 85 */
	struct lesson l;
	struct lesson_action acts[LESSON_MAX_ACTIONS];
	const struct lesson_event evs[] = {
		{EV_MODE, LM_REPEAT, 0}, {EV_CARD, 3, 0}, {EV_SPEECH_DONE, 0, 2}, {EV_VOICE, 85, 3},
	};

	lesson_init(&l, 10, 1);
	for (unsigned i = 0; i < sizeof(evs) / sizeof(evs[0]); i++) {
		int k = lesson_handle(&l, &evs[i], acts);

		for (int j = 0; j < k; j++) {
			struct lesson_face f = lesson_face_of(&acts[j]);

			if (f.emotion && strlen(seen) + strlen(f.emotion) + 2 < sizeof(seen)) {
				strcat(seen, seen[0] ? " " : "");
				strcat(seen, f.emotion);
			}
		}
	}
	LF_EXPECT(!strcmp(seen, "excited speaking listen cheer"), "repeat lesson faces");
#undef LF_EXPECT

	snprintf(d, sizeof(d), "%d/%d checks, repeat lesson: %s%s%s", ok, n, seen,
		 where[0] ? ", first wrong: " : "", where);
	return check(ok == n, "LESSON-FACE", d);
}

/* Animation Engine (anim.c): clip speed from intensity, cross-fade steps,
 * RGB565 mixing against a per-channel reference.
 */
static int anim_tests(void)
{
	struct anim a;
	struct anim_pos p;
	int n = 0, ok = 0;
	char d[160], where[48] = "";

#define ANIM_EXPECT(cond, what)                                                               \
	do {                                                                                  \
		n++;                                                                          \
		if (cond) {                                                                   \
			ok++;                                                                 \
		} else if (!where[0]) {                                                       \
			snprintf(where, sizeof(where), "%s", what);                           \
		}                                                                             \
	} while (0)

	ANIM_EXPECT(anim_period_ms(70) == ANIM_PERIOD_MS, "period at 70");
	ANIM_EXPECT(anim_period_ms(0) == 561 && anim_period_ms(100) == 280 &&
		    anim_period_ms(255) == 280, "period at 0, 100, beyond");
	bool falling = true;

	for (unsigned i = 1; i <= 100; i++) {
		falling = falling && anim_period_ms(i) <= anim_period_ms(i - 1);
	}
	ANIM_EXPECT(falling, "stronger is never slower");

	anim_init(&a);
	ANIM_EXPECT(anim_at(&a, 0).clip == -1, "start: none");
	/* first clip: no fade even when asked (nothing to fade from) */
	anim_play(&a, 3, 70, 400, 1000);
	p = anim_at(&a, 1000);
	ANIM_EXPECT(p.clip == 3 && p.frame == 0 && !p.blending, "first clip cuts");
	ANIM_EXPECT(anim_at(&a, 1329).frame == 0 && anim_at(&a, 1330).frame == 1 &&
		    anim_at(&a, 1000 + 6 * 330).frame == 0, "frames at 330 ms");

	/* same clip, intensity 100: the frame shown stays, then 280 ms frames */
	anim_play(&a, 3, 100, 0, 1700);	/* frame 2 (1660..1990) */
	ANIM_EXPECT(anim_at(&a, 1700).frame == 2 && anim_at(&a, 1700 + 279).frame == 2 &&
		    anim_at(&a, 1700 + 280).frame == 3 && !anim_at(&a, 1700).blending,
		    "new speed keeps the frame");

	/* a new clip with transition 400 ms: 5 steps of 80 ms, rising, then the clip */
	anim_play(&a, 5, 70, 400, 2000);
	unsigned mixes[6], last = 0;
	bool rising = true;

	for (int k = 0; k < 6; k++) {
		p = anim_at(&a, 2000 + 80U * k);
		mixes[k] = p.mix;
		rising = rising && p.mix > last && p.clip == 5;
		last = p.mix;
	}
	ANIM_EXPECT(rising && mixes[0] > 0 && mixes[4] < ANIM_MIX_FULL &&
		    mixes[5] == ANIM_MIX_FULL && anim_at(&a, 2000).frame == 0,
		    "fade steps 400 ms");
	ANIM_EXPECT(anim_at(&a, 2399).blending && !anim_at(&a, 2400).blending, "fade ends");
	anim_play(&a, 6, 70, 0, 3000);
	ANIM_EXPECT(!anim_at(&a, 3000).blending && anim_at(&a, 3000).clip == 6, "0 ms cuts");
	anim_play(&a, 7, 70, 50, 4000);	/* shorter than a step: one half step */
	ANIM_EXPECT(anim_at(&a, 4000).mix == ANIM_MIX_FULL / 2 && !anim_at(&a, 4050).blending,
		    "50 ms fade");
	/* uptime wraps in 49 days: times are differences */
	anim_play(&a, 8, 70, 0, 0xFFFFFF00U);
	ANIM_EXPECT(anim_at(&a, 0xFFFFFF00U + 330).frame == 1 &&
		    anim_at(&a, 0x00000100U + 330 - 0x200).frame == 1, "uptime wrap");

	/* RGB565 mix: ends exact, every channel within 1 of the true mix */
	ANIM_EXPECT(anim_blend565(0x1234, 0xFEDC, 0) == 0x1234 &&
		    anim_blend565(0x1234, 0xFEDC, ANIM_MIX_FULL) == 0xFEDC &&
		    anim_blend565(0xFFFF, 0xFFFF, 13) == 0xFFFF, "mix ends");
	int worst = 0;
	uint32_t x = 12345;

	for (int i = 0; i < 20000; i++) {
		x = x * 1103515245U + 12345U;
		uint16_t f = (uint16_t)(x >> 8);

		x = x * 1103515245U + 12345U;
		uint16_t t = (uint16_t)(x >> 8);
		unsigned w = (x >> 3) % (ANIM_MIX_FULL + 1);
		uint16_t m = anim_blend565(f, t, w);
		static const int shift[3] = {11, 5, 0}, mask[3] = {31, 63, 31};

		for (int c = 0; c < 3; c++) {
			int fc = (f >> shift[c]) & mask[c], tc = (t >> shift[c]) & mask[c];
			int mc = (m >> shift[c]) & mask[c];
			int want = (fc * (ANIM_MIX_FULL - (int)w) + tc * (int)w) / ANIM_MIX_FULL;
			int e = mc > want ? mc - want : want - mc;

			worst = e > worst ? e : worst;
		}
	}
	ANIM_EXPECT(worst <= 1, "mix per channel");
#undef ANIM_EXPECT

	snprintf(d, sizeof(d), "%d/%d checks, fade 400 ms mixes %u %u %u %u %u %u, mix error %d%s%s",
		 ok, n, mixes[0], mixes[1], mixes[2], mixes[3], mixes[4], mixes[5], worst,
		 where[0] ? ", first wrong: " : "", where);
	return check(ok == n, "ANIM", d);
}

/* Emotion Manager (emotion.c): one turn after another, as net_talk.c feeds it.
 * demo: happy 0 (85), speaking 3000 (70), sleeping 27000 (40); one: love 500..1500 (80).
 */
static int emotion_tests(const struct talk_timeline *demo, const struct talk_timeline *one)
{
	static const char trs[] = "{\"type\":\"emotion_timeline\",\"version\":1,"
		"\"session_id\":\"s_42\",\"turn_id\":4,\"seq\":1,\"events\":["
		"{\"start_ms\":0,\"emotion\":\"happy\",\"intensity\":60},"
		"{\"start_ms\":800,\"emotion\":\"sad\",\"intensity\":30,\"transition_ms\":400}]}";
	static const char *const bad_tr[] = {
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":0,\"emotion\":\"sad\",\"intensity\":1,"
		"\"transition_ms\":2001}]}",
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":0,\"emotion\":\"sad\",\"intensity\":1,"
		"\"transition_ms\":-1}]}",
		"{\"type\":\"emotion\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,\"seq\":1,"
		"\"start_ms\":0,\"duration_ms\":300,\"transition_ms\":400,\"emotion\":\"sad\","
		"\"intensity\":1}",
	};
	const int listen = talk_emotion_id("listen"), thinking = talk_emotion_id("thinking"),
		  speaking = talk_emotion_id("speaking"), happy = talk_emotion_id("happy"),
		  offline = talk_emotion_id("offline");
	struct talk_timeline tt, tb;
	struct emo_mgr m;
	struct emo_view v;
	int n = 0, ok = 0, bad = 0;
	char d[160], where[48] = "";

#define EMO_EXPECT(cond, what)                                                                \
	do {                                                                                  \
		n++;                                                                          \
		if (cond) {                                                                   \
			ok++;                                                                 \
		} else if (!where[0]) {                                                       \
			snprintf(where, sizeof(where), "%s", what);                           \
		}                                                                             \
	} while (0)

	for (size_t i = 0; i < sizeof(bad_tr) / sizeof(bad_tr[0]); i++) {
		bad += talk_parse_timeline(bad_tr[i], strlen(bad_tr[i]), "s_42", 4, &tb) < 0;
	}
	EMO_EXPECT(bad == (int)(sizeof(bad_tr) / sizeof(bad_tr[0])), "bad transition_ms");
	EMO_EXPECT(talk_parse_timeline(trs, strlen(trs), "s_42", 4, &tt) == 0 &&
		   tt.transition_ms[0] == 0 && tt.transition_ms[1] == 400, "transition_ms parse");

	emo_init(&m);
	EMO_EXPECT(emo_get(&m, 0).emotion == -1, "start: none");
	emo_link(&m, true, false);
	EMO_EXPECT(emo_get(&m, 0).emotion == offline, "link down: offline");
	emo_link(&m, true, true);
	EMO_EXPECT(emo_get(&m, 0).emotion == -1, "link up: none");

	/* a press without speech: back to none, a server thinking is not taken */
	emo_listen(&m);
	EMO_EXPECT(emo_get(&m, 100).emotion == listen, "listen");
	EMO_EXPECT(!emo_think(&m, 150), "thinking while the child talks");
	emo_listen_end(&m, false, 200);
	EMO_EXPECT(emo_get(&m, 200).emotion == -1, "no audio: none");
	EMO_EXPECT(!emo_think(&m, 300) && emo_get(&m, 300).emotion == -1, "thinking, no turn");

	/* a turn: thinking for 15 s at most, and again after a server thinking */
	emo_listen(&m);
	emo_listen_end(&m, true, 1000);
	v = emo_get(&m, 1000);
	EMO_EXPECT(v.emotion == thinking && v.intensity == EMO_INTENSITY, "thinking");
	EMO_EXPECT(emo_get(&m, 1000 + EMO_THINK_MS).emotion == thinking, "thinking at 15 s");
	EMO_EXPECT(emo_get(&m, 1001 + EMO_THINK_MS).emotion == -1, "thinking over after 15 s");
	EMO_EXPECT(emo_think(&m, 20000) && emo_get(&m, 20000).emotion == thinking,
		   "server thinking after the time-out");
	EMO_EXPECT(emo_think(&m, 30000) && emo_get(&m, 44000).emotion == thinking,
		   "server thinking keeps it");

	/* the reply: speaking until the timeline comes, then its events */
	emo_reply_start(&m);
	EMO_EXPECT(emo_get(&m, 44100).emotion == speaking, "reply without timeline");
	emo_timeline(&m, demo);
	emo_heard(&m, 0);
	v = emo_get(&m, 44200);
	EMO_EXPECT(v.emotion == happy && v.intensity == 85, "timeline at 0 ms");
	emo_heard(&m, 3000);
	v = emo_get(&m, 47200);
	EMO_EXPECT(v.emotion == speaking && v.intensity == 70, "timeline at 3000 ms");
	EMO_EXPECT(!emo_think(&m, 47300) && emo_get(&m, 47300).emotion == speaking,
		   "late thinking over a reply");
	emo_heard(&m, 40000);
	EMO_EXPECT(emo_get(&m, 84000).emotion == talk_emotion_id("sleeping"),
		   "no thinking time-out in a reply");
	emo_reply_end(&m);
	EMO_EXPECT(emo_get(&m, 84100).emotion == -1, "reply end: none");

	/* a single emotion: idle around it; transitions from the timeline */
	emo_listen(&m);
	emo_listen_end(&m, true, 90000);
	emo_reply_start(&m);
	emo_timeline(&m, one);
	emo_heard(&m, 100);
	EMO_EXPECT(emo_get(&m, 90100).emotion == 0, "single emotion: idle before");
	emo_heard(&m, 700);
	v = emo_get(&m, 90700);
	EMO_EXPECT(v.emotion == talk_emotion_id("love") && v.intensity == 80, "single emotion");
	emo_heard(&m, 1500);
	EMO_EXPECT(emo_get(&m, 91500).emotion == 0, "single emotion: idle after");
	emo_timeline(&m, &tt);
	emo_heard(&m, 900);
	v = emo_get(&m, 91600);
	EMO_EXPECT(v.emotion == talk_emotion_id("sad") && v.intensity == 30 &&
		   v.transition_ms == 400, "transition_ms out");

	/* the child talks over the reply: listen stays when the player ends */
	emo_listen(&m);
	emo_heard(&m, 5000);
	EMO_EXPECT(emo_get(&m, 92000).emotion == listen, "talking over a reply");
	emo_reply_end(&m);
	EMO_EXPECT(emo_get(&m, 92100).emotion == listen, "old reply end keeps listen");
	emo_reply_start(&m);
	EMO_EXPECT(emo_get(&m, 92200).emotion == listen, "old reply start keeps listen");
	emo_listen_end(&m, true, 93000);
	EMO_EXPECT(emo_get(&m, 93000).emotion == thinking, "then thinking");
	emo_reply_end(&m);
	EMO_EXPECT(emo_get(&m, 93050).emotion == -1 && !emo_think(&m, 93060),
		   "reply without audio ends thinking");
	emo_listen(&m);
	emo_listen_end(&m, true, 93080);

	/* seq counts changes, not calls */
	uint32_t s0 = emo_get(&m, 93100).seq, s1 = emo_get(&m, 93200).seq;

	emo_link(&m, true, false);
	emo_reply_start(&m);
	emo_reply_end(&m);
	v = emo_get(&m, 93300);
	EMO_EXPECT(s1 == s0 && v.seq == s0 + 1 && v.emotion == offline, "seq and offline");
#undef EMO_EXPECT

	snprintf(d, sizeof(d), "%d/%d checks%s%s", ok, n, where[0] ? ", first wrong: " : "",
		 where);
	return check(ok == n, "EMO-MGR", d);
}

static int net_tests(void)
{
	static const char q56[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	uint8_t sha[20], sha2[20];
	char req[256], acc[29], d[200];
	int fails = 0;

	ws_sha1("abc", 3, sha);
	ws_sha1(q56, strlen(q56), sha2);
	bool sha_ok = hex_is(sha, 20, "a9993e364706816aba3e25717850c26c9cd0d89d") &&
		      hex_is(sha2, 20, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
	/* RFC 6455 1.3: nonce "the sample nonce" */
	int rl = ws_request(req, sizeof(req), "192.168.100.5", 8765, TALK_PATH,
			    (const uint8_t *)"the sample nonce", acc);
	bool key_ok = rl > 0 && strstr(req, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n") &&
		      strcmp(acc, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0;
	static const char resp[] = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
				   "Connection: Upgrade\r\nsec-websocket-accept:  "
				   "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
	static const char resp_bad[] = "HTTP/1.1 101 OK\r\nSec-WebSocket-Accept: AAAA\r\n\r\n";
	static const char resp_404[] = "HTTP/1.1 404 Not Found\r\n\r\n";
	size_t he = ws_header_end(resp, sizeof(resp) - 1);
	bool resp_ok = he == sizeof(resp) - 1 && ws_response_ok(resp, he, acc) == 0 &&
		       ws_response_ok(resp_bad, sizeof(resp_bad) - 1, acc) != 0 &&
		       ws_response_ok(resp_404, sizeof(resp_404) - 1, acc) != 0 &&
		       ws_header_end(resp, 20) == 0;

	snprintf(d, sizeof(d), "SHA-1 %s, request %d bytes, key %s, answer %s",
		 sha_ok ? "ok" : "WRONG", rl, key_ok ? "ok" : "WRONG", resp_ok ? "ok" : "WRONG");
	fails += check(sha_ok && key_ok && resp_ok, "WS-HANDSHAKE", d);

	/* client frame: header sizes, masking */
	static const uint8_t mask[4] = {0x37, 0xfa, 0x21, 0x3d};
	uint8_t h[14], hello[5] = {'H', 'e', 'l', 'l', 'o'};
	int h1 = ws_frame_header(h, WS_TEXT, 5, mask);

	ws_mask(hello, 5, mask, 0);
	/* RFC 6455 5.7: masked "Hello" = 81 85 37 fa 21 3d 7f 9f 4d 51 58 */
	bool tx_ok = h1 == 6 && hex_is(h, 6, "818537fa213d") && hex_is(hello, 5, "7f9f4d5158");
	tx_ok = tx_ok && ws_frame_header(h, WS_BINARY, TALK_FRAME_BYTES, mask) == 8 &&
		h[0] == 0x82 && h[1] == (0x80 | 126) && h[2] == 2 && h[3] == 0x80 &&
		ws_frame_header(h, WS_BINARY, 70000, mask) == 14 && h[1] == 0xff;

	/* server frames, fed one byte at a time: text, 300-byte binary, empty
	 * ping, a 400-byte frame larger than the buffer (skipped), close
	 */
	static uint8_t stream[800];
	size_t sn = 0;

	stream[sn++] = 0x81;
	stream[sn++] = 2;
	stream[sn++] = 'h';
	stream[sn++] = 'i';
	stream[sn++] = 0x82;
	stream[sn++] = 126;
	stream[sn++] = 1;
	stream[sn++] = 44;
	for (int i = 0; i < 300; i++) {
		stream[sn++] = (uint8_t)i;
	}
	stream[sn++] = 0x89;
	stream[sn++] = 0;
	stream[sn++] = 0x82;
	stream[sn++] = 126;
	stream[sn++] = 400 >> 8;
	stream[sn++] = 400 & 0xff;
	sn += 400;
	stream[sn++] = 0x88;
	stream[sn++] = 0;
	static uint8_t rbuf[320];
	struct ws_rx rx;
	int ops[8], nops = 0;
	size_t lens[8];
	bool bin_ok = false;

	ws_rx_init(&rx, rbuf, 300);
	for (size_t i = 0; i < sn;) {
		int op;
		size_t len;
		size_t u = ws_rx_feed(&rx, stream + i, 1, &op, &len);

		i += u ? u : 1;
		if (op >= 0 && nops < 8) {
			if (op == WS_BINARY) {
				bin_ok = len == 300 && rbuf[0] == 0 && rbuf[299] == (uint8_t)299;
			}
			ops[nops] = op;
			lens[nops++] = len;
		}
	}
	/* the same stream in one piece */
	int whole = 0;

	ws_rx_init(&rx, rbuf, 300);
	for (size_t i = 0; i < sn;) {
		int op;
		size_t len;

		i += ws_rx_feed(&rx, stream + i, sn - i, &op, &len);
		whole += op >= 0;
	}
	/* a masked frame from the server is a protocol error */
	static const uint8_t masked[] = {0x81, 0x82, 1, 2, 3, 4, 'a', 'b'};
	int mop;
	size_t mlen;

	ws_rx_init(&rx, rbuf, 300);
	ws_rx_feed(&rx, masked, sizeof(masked), &mop, &mlen);
	bool rx_ok = nops == 4 && ops[0] == WS_TEXT && lens[0] == 2 && ops[1] == WS_BINARY &&
		     bin_ok && ops[2] == WS_PING && lens[2] == 0 && ops[3] == WS_CLOSE &&
		     whole == 4 && mop == -2;

	snprintf(d, sizeof(d), "client frames %s; server frames %d (text, binary 300 B, ping, "
			       "close; 400 B skipped) %s, whole stream %d, masked -> %d",
		 tx_ok ? "ok" : "WRONG", nops, rx_ok ? "ok" : "WRONG", whole, mop);
	fails += check(tx_ok && rx_ok, "WS-FRAMES", d);

	/* talk messages */
	char m[200], sid[TALK_ID_MAX], host[40];
	long v = 0, turn = 0, fr = 0;
	int port = 0, port2 = 0;
	bool msg_ok = talk_hello(m, sizeof(m), "dmis31-a1b2c3") > 0 &&
		      strcmp(m, "{\"type\":\"hello\",\"version\":1,\"device_id\":\"dmis31-a1b2c3\"}") == 0;

	msg_ok = msg_ok && talk_audio_end(m, sizeof(m), "s_42", 3, 150, 2, "release") > 0 &&
		 talk_json_int(m, strlen(m), "turn_id", &turn) == 0 && turn == 3 &&
		 talk_json_int(m, strlen(m), "frames", &fr) == 0 && fr == 150 &&
		 talk_hello(m, sizeof(m), "bad id\"") < 0 && talk_ready(m, 10, "s_42") < 0 &&
		 talk_audio_start(m, sizeof(m), "s_42", 1) > 0 && strstr(m, "\"rate\":16000");
	static const char welcome[] = " { \"type\" : \"welcome\", \"meta\": {\"session_id\": "
				      "\"inner\"}, \"version\":1, \"session_id\":\"S-9_x\" } ";
	bool json_ok = talk_json_str(welcome, strlen(welcome), "session_id", sid, sizeof(sid)) == 0 &&
		       strcmp(sid, "S-9_x") == 0 &&
		       talk_json_int(welcome, strlen(welcome), "version", &v) == 0 && v == 1 &&
		       talk_json_str(welcome, strlen(welcome), "missing", sid, sizeof(sid)) < 0 &&
		       talk_json_str(welcome, strlen(welcome), "version", sid, sizeof(sid)) < 0 &&
		       talk_json_str(welcome, strlen(welcome), "session_id", sid, 3) < 0;
	bool srv_ok = talk_parse_server("192.168.100.20", host, sizeof(host), &port) == 0 &&
		      port == TALK_PORT && strcmp(host, "192.168.100.20") == 0 &&
		      talk_parse_server("pc.local:9000", host, sizeof(host), &port2) == 0 &&
		      port2 == 9000 && talk_parse_server("pc:0", host, sizeof(host), &port) < 0 &&
		      talk_parse_server(":80", host, sizeof(host), &port) < 0 &&
		      talk_parse_server("a b", host, sizeof(host), &port) < 0;

	/* reply messages: escapes in LLM text, turn_end back */
	static const char reply[] = "{\"type\":\"turn_start\",\"turn_id\":4,\"text\":\"He said "
				    "\\\"hi\\\"\\nA\\u0042 caf\xc3\xa9\"}";
	char txt[64];
	long rt = 0;
	bool reply_ok = talk_json_str(reply, strlen(reply), "text", txt, sizeof(txt)) == 0 &&
			strcmp(txt, "He said \"hi\"\nAB caf?") == 0 &&
			talk_json_int(reply, strlen(reply), "turn_id", &rt) == 0 && rt == 4 &&
			talk_json_str("{\"t\":\"a\\x\"}", 10, "t", txt, sizeof(txt)) < 0 &&
			talk_turn_end(m, sizeof(m), "s_42", 4, 2920, 1, "done") > 0 &&
			strcmp(m, "{\"type\":\"turn_end\",\"session_id\":\"s_42\",\"turn_id\":4,"
				  "\"played_ms\":2920,\"late_blocks\":1,\"reason\":\"done\"}") == 0 &&
			talk_ack(m, sizeof(m), "s_42", 4, 1) > 0 &&
			strcmp(m, "{\"type\":\"ack\",\"session_id\":\"s_42\",\"turn_id\":4,"
				  "\"seq\":1}") == 0 &&
			talk_ready(m, sizeof(m), "s_42") > 0 &&
			strcmp(m, "{\"type\":\"ready\",\"version\":1,\"session_id\":\"s_42\"}") == 0;

	json_ok = json_ok && reply_ok;
	snprintf(d, sizeof(d), "messages %s, JSON lookups %s, server address %s",
		 msg_ok ? "ok" : "WRONG", json_ok ? "ok" : "WRONG", srv_ok ? "ok" : "WRONG");
	fails += check(msg_ok && json_ok && srv_ok, "TALK-PROTO", d);

	/* emotion timelines: the demo timeline, a single emotion, and what must fail */
	static const char tl[] = "{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":"
		"\"s_42\",\"turn_id\":4,\"seq\":1,\"events\":[ {\"start_ms\":0,\"emotion\":"
		"\"happy\",\"intensity\":85}, {\"emotion\":\"speaking\",\"start_ms\":3000,"
		"\"intensity\":70},{\"start_ms\":27000,\"emotion\":\"sleeping\",\"intensity\":40}]}";
	static const char one[] = "{\"type\":\"emotion\",\"version\":1,\"session_id\":\"s_42\","
		"\"turn_id\":4,\"seq\":1,\"start_ms\":500,\"duration_ms\":1000,"
		"\"transition_ms\":0,\"emotion\":\"love\",\"intensity\":80}";
	static const char *const bad[] = {
		/* not rising */
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":10,\"emotion\":\"sad\",\"intensity\":1},"
		"{\"start_ms\":10,\"emotion\":\"sad\",\"intensity\":1}]}",
		/* unknown emotion */
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":0,\"emotion\":\"angry\",\"intensity\":1}]}",
		/* other session */
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_43\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":0,\"emotion\":\"sad\",\"intensity\":1}]}",
		/* intensity out of range */
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[{\"start_ms\":0,\"emotion\":\"sad\",\"intensity\":101}]}",
		/* no events */
		"{\"type\":\"emotion_timeline\",\"version\":1,\"session_id\":\"s_42\",\"turn_id\":4,"
		"\"seq\":1,\"events\":[]}",
	};
	struct talk_timeline t1 = {0}, t2 = {0}, t3;
	int bad_ok = 0;

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		bad_ok += talk_parse_timeline(bad[i], strlen(bad[i]), "s_42", 4, &t3) < 0;
	}
	int happy = talk_emotion_id("happy"), speaking = talk_emotion_id("speaking");
	bool tl_ok = talk_parse_timeline(tl, strlen(tl), "s_42", 4, &t1) == 0 && t1.count == 3 &&
		     talk_emotion_at(&t1, 0) == happy && talk_emotion_at(&t1, 2999) == happy &&
		     talk_emotion_at(&t1, 3000) == speaking &&
		     talk_emotion_at(&t1, 40000) == talk_emotion_id("sleeping") &&
		     talk_parse_timeline(tl, strlen(tl), "s_42", 5, &t3) < 0 &&
		     talk_parse_timeline(one, strlen(one), "s_42", 4, &t2) == 0 &&
		     talk_emotion_at(&t2, 100) == 0 && talk_emotion_at(&t2, 700) == talk_emotion_id("love") &&
		     talk_emotion_at(&t2, 1500) == 0 &&
		     bad_ok == (int)(sizeof(bad) / sizeof(bad[0]));

	snprintf(d, sizeof(d), "demo timeline %u events, single emotion %s, %d/%u bad ones refused",
		 t1.count, t2.duration_ms == 1000 ? "ok" : "WRONG", bad_ok,
		 (unsigned)(sizeof(bad) / sizeof(bad[0])));
	fails += check(tl_ok, "TALK-EMOTION", d);

	/* Architecture.xlsx names ("surprised", "neutral") and "thinking" */
	static const char alias[] = "{\"type\":\"emotion_timeline\",\"version\":1,"
		"\"session_id\":\"s_42\",\"turn_id\":4,\"seq\":1,\"events\":["
		"{\"start_ms\":0,\"emotion\":\"surprised\",\"intensity\":90},"
		"{\"start_ms\":600,\"emotion\":\"happy\",\"intensity\":80},"
		"{\"start_ms\":3500,\"emotion\":\"neutral\",\"intensity\":50}]}";
	static const char think[] = "{\"type\":\"thinking\",\"session_id\":\"s_42\","
		"\"turn_id\":4}";
	static const char *const bad_think[] = {
		"{\"type\":\"thinking\",\"session_id\":\"s_43\",\"turn_id\":4}",
		"{\"type\":\"thinking\",\"session_id\":\"s_42\",\"turn_id\":0}",
		"{\"type\":\"thinking\",\"session_id\":\"s_42\"}",
		"{\"type\":\"turn_start\",\"session_id\":\"s_42\",\"turn_id\":4}",
	};
	struct talk_timeline t4 = {0};
	long think_turn = 0, tb;
	int think_bad = 0;

	for (size_t i = 0; i < sizeof(bad_think) / sizeof(bad_think[0]); i++) {
		think_bad += talk_parse_thinking(bad_think[i], strlen(bad_think[i]), "s_42", &tb) < 0;
	}
	bool al_ok = talk_emotion_id("surprised") == talk_emotion_id("surprise") &&
		     talk_emotion_id("neutral") == talk_emotion_id("idle") &&
		     talk_emotion_id("angry") < 0 &&
		     talk_parse_timeline(alias, strlen(alias), "s_42", 4, &t4) == 0 && t4.count == 3 &&
		     talk_emotion_at(&t4, 0) == talk_emotion_id("surprise") &&
		     talk_emotion_at(&t4, 600) == happy && talk_emotion_at(&t4, 3600) == 0 &&
		     talk_parse_thinking(think, strlen(think), "s_42", &think_turn) == 0 && think_turn == 4 &&
		     think_bad == (int)(sizeof(bad_think) / sizeof(bad_think[0]));

	snprintf(d, sizeof(d), "surprised/neutral timeline %u events, thinking turn %ld, %d/%u bad "
		 "thinking refused", t4.count, think_turn, think_bad,
		 (unsigned)(sizeof(bad_think) / sizeof(bad_think[0])));
	fails += check(al_ok, "TALK-ALIAS", d);
	fails += emotion_tests(&t1, &t2);
	fails += anim_tests();
	fails += amgr_tests();
	fails += lesson_face_tests();
	return fails;
}

int selftest_run(selftest_out_fn out)
{
	out_fn = out;
	return story_tests() + lesson_tests() + screen_tests() + vision_tests() + audio_tests() +
	       vad_tests() + tts_tests() + progress_tests() + io_tests() + net_tests();
}
