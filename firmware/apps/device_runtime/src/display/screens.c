/* Robot screens, see screens.h. SPDX-License-Identifier: Apache-2.0 */
#include <stdio.h>
#include <string.h>

#include "fonts.h"
#include "screens.h"

#define C_BG     GFX_RGB(255, 248, 231)
#define C_INK    GFX_RGB(30, 40, 80)
#define C_GREY   GFX_RGB(160, 160, 170)
#define C_MARK   GFX_RGB(255, 214, 80)
#define C_HEAD   GFX_RGB(60, 160, 170)
#define C_WHITE  GFX_RGB(255, 255, 255)
#define C_BTN    GFX_RGB(255, 236, 200)
#define C_GOLD   GFX_RGB(255, 190, 30)
#define C_GREEN  GFX_RGB(90, 180, 110)
#define C_PANEL  GFX_RGB(236, 228, 210)

/* Layout metrics: large for the 4.3" panel, small for the 160x80 LCD. */
struct metrics {
	const struct gfx_font *body, *big, *small, *mid;	/* mid: big words that do not fit */
	int margin, head, pitch, pad, radius;
};

static const struct metrics M_LARGE = {&font_m, &font_l, &font_s, &font_ml, 16, 40, 36, 4, 12};
static const struct metrics M_SMALL = {&font_s, &font_m, &font_s, &font_s, 4, 0, 17, 2, 4};

static const struct metrics *metrics(int w)
{
	return w >= 320 ? &M_LARGE : &M_SMALL;
}

static const char *const MODE_NAME[4] = {"Story", "Cards", "Repeat", "Quiz"};

void scr_init(struct scr_state *st, enum scr_kind kind)
{
	memset(st, 0, sizeof(*st));
	st->kind = kind;
	st->mark = -1;
}

bool scr_word_color(const char *word, gfx_color *c)
{
	static const struct {
		const char *w;
		gfx_color c;
	} tab[] = {
		{"red", GFX_RGB(230, 40, 40)},	   {"blue", GFX_RGB(40, 90, 230)},
		{"green", GFX_RGB(40, 170, 60)},   {"yellow", GFX_RGB(250, 220, 30)},
		{"pink", GFX_RGB(255, 130, 190)},  {"purple", GFX_RGB(140, 60, 190)},
		{"orange", GFX_RGB(255, 140, 20)}, {"black", GFX_RGB(0, 0, 0)},
		{"white", GFX_RGB(255, 255, 255)}, {"brown", GFX_RGB(130, 80, 40)},
	};

	for (unsigned i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
		if (!strcmp(word, tab[i].w)) {
			*c = tab[i].c;
			return true;
		}
	}
	return false;
}

static const char *number_digits(const char *word)
{
	static const char *const n[] = {"one", "two",	"three", "four", "five",
					"six", "seven", "eight", "nine", "ten"};
	static const char *const d[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};

	for (int i = 0; i < 10; i++) {
		if (!strcmp(word, n[i])) {
			return d[i];
		}
	}
	return NULL;
}

/* Centred line of text; returns its op. */
static struct gfx_op *text_c(struct gfx_scene *sc, const struct gfx_font *f, int cx, int y,
			     const char *s, gfx_color c)
{
	return gfx_text(sc, f, cx - gfx_text_width(f, s, -1) / 2, y, s, -1, c);
}

/* The big font, else the middle one, else the body font, whichever first
 * fits the word into avail pixels.
 */
static const struct gfx_font *fit(const struct metrics *m, const char *s, int avail)
{
	if (gfx_text_width(m->big, s, -1) <= avail) {
		return m->big;
	}
	return gfx_text_width(m->mid, s, -1) <= avail ? m->mid : m->body;
}

/* Up to 5 stars centred on cx; the first n gold. */
static void stars(struct gfx_scene *sc, int cx, int y, int size, int n, int total)
{
	int gap = size / 5, w = total * size + (total - 1) * gap;

	for (int i = 0; i < total; i++) {
		gfx_star(sc, cx - w / 2 + i * (size + gap), y, size, i < n ? C_GOLD : C_PANEL);
	}
}

static void header(struct gfx_scene *sc, const struct metrics *m, const char *left,
		   const char *right)
{
	if (m->head == 0) {
		return;
	}
	const struct gfx_font *f = m->small;
	int y = (m->head - f->height) / 2;

	gfx_fill(sc, 0, 0, sc->w, m->head, 0, C_HEAD);
	gfx_text(sc, f, m->margin, y, left, -1, C_WHITE);
	if (right && *right) {
		gfx_text(sc, f, sc->w - m->margin - gfx_text_width(f, right, -1), y, right, -1,
			 C_WHITE);
	}
}

/* ------------------------------------------------------------ story page */
static int word_count(const char *s)
{
	int n = 0;

	for (bool in = false; *s; s++) {
		if (*s != ' ' && !in) {
			n++;
		}
		in = *s != ' ';
	}
	return n;
}

int scr_story_layout(const struct scr_state *st, int w, int h, struct scr_word *out, int max)
{
	const struct metrics *m = metrics(w);
	const struct gfx_font *f = m->body;
	int space = f->glyphs[' ' - f->first].adv;
	int x0 = m->margin + m->pad, x1 = w - m->margin - m->pad;
	int y = m->head + m->margin, ybot = h - m->margin;
	int x = x0, idx = 0, n = 0;
	const char *s = st->text;

	while (*s && n < max) {
		while (*s == ' ') {
			s++;
		}
		if (!*s) {
			break;
		}
		const char *e = s;

		while (*e && *e != ' ') {
			e++;
		}
		int len = (int)(e - s), ww = gfx_text_width(f, s, len);

		if (idx >= st->first) {
			if (x > x0 && x + ww > x1) {
				x = x0;
				y += m->pitch;
			}
			if (y + f->height > ybot) {
				break;
			}
			out[n].off = (int16_t)(s - st->text);
			out[n].len = (int16_t)len;
			out[n].box = (struct gfx_rect){(int16_t)x, (int16_t)y, (int16_t)ww,
						       (int16_t)f->height};
			n++;
			x += ww + space;
		}
		idx++;
		s = e;
	}
	return n;
}

static struct gfx_rect mark_box(struct gfx_rect b, const struct metrics *m);

int scr_story_sentence(struct scr_state *st, const char *sentence, int w, int h,
		       struct gfx_rect *dirty)
{
	int before = word_count(st->text);
	size_t tl = strlen(st->text), sl = strlen(sentence);

	if (before > 0 && tl + 1 + sl < sizeof(st->text)) {
		struct scr_state t = *st;
		struct scr_word words[SCR_PAGE_WORDS];

		t.text[tl] = ' ';
		memcpy(&t.text[tl + 1], sentence, sl + 1);
		int all = word_count(t.text);

		if (all - st->first <= SCR_PAGE_WORDS &&
		    scr_story_layout(&t, w, h, words, SCR_PAGE_WORDS) == all - st->first) {
			const struct metrics *m = metrics(w);
			struct gfx_rect r = {0, 0, 0, 0};
			/* the old mark turns to ink, the new words appear */
			int from = st->mark >= st->first && st->mark < before ? st->mark : before;

			for (int i = from; i < all; i++) {
				r = gfx_union(r, mark_box(words[i - st->first].box, m));
			}
			memcpy(st->text, t.text, sizeof(st->text));
			st->mark = before;
			if (dirty) {
				*dirty = r;
			}
			return before;
		}
	}
	/* new page */
	snprintf(st->text, sizeof(st->text), "%s", sentence);
	st->first = 0;
	st->mark = 0;
	if (dirty) {
		*dirty = (struct gfx_rect){0, 0, (int16_t)w, (int16_t)h};
	}
	return 0;
}

static struct gfx_rect mark_box(struct gfx_rect b, const struct metrics *m)
{
	return (struct gfx_rect){(int16_t)(b.x - m->pad), (int16_t)(b.y - 1),
				 (int16_t)(b.w + 2 * m->pad), (int16_t)(b.h + 2)};
}

/* Boxes of the words whose colour changes when the mark moves from a to b:
 * every word from the lower to the higher index (they turn from grey to ink
 * or back), clipped to the page.
 */
static struct gfx_rect marks_between(const struct scr_word *words, int n, int first, int a, int b,
				     const struct metrics *m)
{
	struct gfx_rect r = {0, 0, 0, 0};
	int lo = a < b ? a : b, hi = a < b ? b : a;

	if (a == b) {
		return r;
	}

	if (lo < 0) {	/* no mark before or after: every word changes colour */
		lo = first;
		hi = first + n - 1;
	}
	for (int i = lo < first ? first : lo; i <= hi && i < first + n; i++) {
		r = gfx_union(r, mark_box(words[i - first].box, m));
	}
	return r;
}

struct gfx_rect scr_story_mark(struct scr_state *st, int i, int w, int h)
{
	const struct metrics *m = metrics(w);
	struct scr_word words[SCR_PAGE_WORDS];
	int old = st->mark;
	int n = scr_story_layout(st, w, h, words, SCR_PAGE_WORDS);
	struct gfx_rect all = {0, 0, (int16_t)w, (int16_t)h};

	st->mark = i;
	if (i >= 0 && (i < st->first || i >= st->first + n)) {
		st->first = i;	/* turn the page: the marked word starts it */
		return all;
	}
	return marks_between(words, n, st->first, old, i, m);
}

static void build_story(struct gfx_scene *sc, const struct scr_state *st, const struct metrics *m)
{
	struct scr_word words[SCR_PAGE_WORDS];
	int n = scr_story_layout(st, sc->w, sc->h, words, SCR_PAGE_WORDS);

	header(sc, m, "Story time", st->word);
	for (int k = 0; k < n; k++) {
		int i = st->first + k;
		gfx_color c = st->mark < 0 || i < st->mark ? C_INK : C_GREY;

		if (i == st->mark) {
			struct gfx_rect b = mark_box(words[k].box, m);

			gfx_fill(sc, b.x, b.y, b.w, b.h, m->radius / 2, C_MARK);
			c = C_INK;
		}
		gfx_text(sc, m->body, words[k].box.x, words[k].box.y, &st->text[words[k].off],
			 words[k].len, c);
	}
}

/* ------------------------------------------------------------- other screens */
static void menu_button(const struct metrics *m, int w, int h, int i, struct gfx_rect *r)
{
	int top = m->head + m->margin, bw = (w - 3 * m->margin) / 2;
	int foot = m->head ? m->small->height + m->margin : 0;
	int bh = (h - top - foot - 2 * m->margin) / 2;

	r->x = (int16_t)(m->margin + (i % 2) * (bw + m->margin));
	r->y = (int16_t)(top + (i / 2) * (bh + m->margin));
	r->w = (int16_t)bw;
	r->h = (int16_t)bh;
}

static void build_menu(struct gfx_scene *sc, const struct scr_state *st, const struct metrics *m)
{
	header(sc, m, "Mam Bloom", "");
	for (int i = 0; i < 4; i++) {
		struct gfx_rect r;

		menu_button(m, sc->w, sc->h, i, &r);
		gfx_fill(sc, r.x, r.y, r.w, r.h, m->radius, i == st->sel ? C_MARK : C_BTN);
		text_c(sc, m->body, r.x + r.w / 2, r.y + (r.h - m->body->height) / 2, MODE_NAME[i],
		       C_INK);
	}
	if (m->head) {
		text_c(sc, m->small, sc->w / 2, sc->h - m->margin - m->small->height,
		       "Show me a card, or press the button!", C_INK);
	}
}

static void build_card(struct gfx_scene *sc, const struct scr_state *st, const struct metrics *m,
		       const char *line2)
{
	gfx_color sw;
	const char *digits = number_digits(st->word);
	int w = sc->w, h = sc->h;
	/* picture area: square on the left (large) or none (small) */
	int pic = m->head ? h - m->head - 2 * m->margin : 0;
	int tx = pic ? m->margin + pic + (w - m->margin - pic) / 2 : w / 2;
	int top = m->head + m->margin;

	header(sc, m, st->title[0] ? st->title : "Cards", st->category);
	if (pic) {
		int px = m->margin, py = top;

		gfx_fill(sc, px, py, pic, pic, m->radius, C_PANEL);
		if (scr_word_color(st->word, &sw)) {
			gfx_fill(sc, px + pic / 6, py + pic / 6, pic * 2 / 3, pic * 2 / 3, pic / 3,
				 sw);
		} else if (digits) {
			text_c(sc, m->big, px + pic / 2, py + (pic - m->big->height) / 2, digits,
			       C_INK);
		} else {
			/* card pictures come from the SD card later (R-L05) */
			text_c(sc, m->small, px + pic / 2, py + (pic - m->small->height) / 2,
			       "picture", C_GREY);
		}
	} else if (scr_word_color(st->word, &sw)) {
		gfx_fill(sc, 0, h - 8, w, 8, 0, sw);
	}
	int avail = pic ? w - pic - 3 * m->margin : w - 2 * m->margin;
	const struct gfx_font *f = fit(m, st->word, avail);
	int wy = top + (h - top - f->height) / 2 - (line2 ? m->body->height / 2 : 0);

	text_c(sc, f, tx, wy, st->word, C_INK);
	if (line2) {
		text_c(sc, m->body, tx, wy + m->big->height + m->pad, line2, C_GREEN);
	}
}

static struct gfx_rect level_bar(const struct metrics *m, int w, int h)
{
	int bh = m->head ? 24 : 6;

	return (struct gfx_rect){(int16_t)(m->margin * 4), (int16_t)(h - m->margin - bh),
				 (int16_t)(w - m->margin * 8), (int16_t)bh};
}

static void build_listen(struct gfx_scene *sc, const struct scr_state *st,
			 const struct metrics *m)
{
	struct gfx_rect b = level_bar(m, sc->w, sc->h);
	int lv = st->level < 0 ? 0 : st->level > 100 ? 100 : st->level;

	header(sc, m, "Your turn!", st->category);
	text_c(sc, m->body, sc->w / 2, m->head + m->margin, m->head ? "Say:" : "Say it!",
	       C_GREEN);
	text_c(sc, fit(m, st->word, sc->w - 2 * m->margin), sc->w / 2,
	       (sc->h - m->big->height) / 2, st->word, C_INK);
	gfx_fill(sc, b.x, b.y, b.w, b.h, b.h / 2, C_PANEL);
	if (lv) {
		gfx_fill(sc, b.x, b.y, b.w * lv / 100, b.h, b.h / 2, C_GREEN);
	}
}

static void build_feedback(struct gfx_scene *sc, const struct scr_state *st,
			   const struct metrics *m)
{
	int size = m->head ? 72 : 28;
	int y = m->head + (sc->h - m->head - size - m->body->height - m->margin) / 2;

	header(sc, m, "Well done", "");
	stars(sc, sc->w / 2, y, size, st->stars, 3);
	text_c(sc, m->body, sc->w / 2, y + size + m->margin, st->text, C_INK);
}

void scr_build(struct gfx_scene *sc, const struct scr_state *st, int w, int h)
{
	const struct metrics *m = metrics(w);

	gfx_scene_init(sc, w, h, C_BG);
	switch (st->kind) {
	case SCR_BOOT:
		text_c(sc, fit(m, "Mam Bloom", w - 2 * m->margin), w / 2, h / 2 - m->big->height,
		       "Mam Bloom", C_HEAD);
		text_c(sc, m->small, w / 2, h / 2 + m->margin, st->text, C_INK);
		break;
	case SCR_MENU:
		build_menu(sc, st, m);
		break;
	case SCR_SCAN:
		header(sc, m, st->title[0] ? st->title : "Cards", "");
		/* card outline */
		{
			int ch = h - m->head - 4 * m->margin - m->body->height, cw = ch * 3 / 4;
			int cx = (w - cw) / 2, cy = m->head + m->margin;

			if (ch > 8) {
				gfx_fill(sc, cx, cy, cw, ch, m->radius, C_HEAD);
				gfx_fill(sc, cx + 4, cy + 4, cw - 8, ch - 8, m->radius, C_BG);
			}
			text_c(sc, m->body, w / 2, h - m->margin - m->body->height,
			       "Show me a card!", C_INK);
		}
		break;
	case SCR_CARD:
		build_card(sc, st, m, NULL);
		break;
	case SCR_ASK:
		header(sc, m, "Quiz", "");
		text_c(sc, m->body, w / 2, m->head + m->margin, "Show me", C_GREEN);
		text_c(sc, fit(m, st->word, w - 2 * m->margin), w / 2,
		       (h - m->big->height) / 2 + m->pad, st->word, C_INK);
		break;
	case SCR_LISTEN:
		build_listen(sc, st, m);
		break;
	case SCR_FEEDBACK:
		build_feedback(sc, st, m);
		break;
	case SCR_STORY:
		build_story(sc, st, m);
		break;
	default:
		break;
	}
}

struct gfx_rect scr_dirty(const struct scr_state *a, const struct scr_state *b, int w, int h)
{
	const struct metrics *m = metrics(w);
	struct gfx_rect all = {0, 0, (int16_t)w, (int16_t)h};

	if (a->kind != b->kind || strcmp(a->word, b->word) || strcmp(a->title, b->title) ||
	    strcmp(a->text, b->text) || a->stars != b->stars || a->first != b->first ||
	    strcmp(a->category, b->category)) {
		return all;
	}
	struct gfx_rect r = {0, 0, 0, 0};

	if (a->sel != b->sel && a->kind == SCR_MENU) {
		struct gfx_rect ra, rb;

		menu_button(m, w, h, a->sel, &ra);
		menu_button(m, w, h, b->sel, &rb);
		r = gfx_union(ra, rb);
	}
	if (a->level != b->level && a->kind == SCR_LISTEN) {
		r = gfx_union(r, level_bar(m, w, h));
	}
	if (a->mark != b->mark && a->kind == SCR_STORY) {
		struct scr_word words[SCR_PAGE_WORDS];
		int n = scr_story_layout(b, w, h, words, SCR_PAGE_WORDS);

		r = gfx_union(r, marks_between(words, n, b->first, a->mark, b->mark, m));
	}
	return r;
}
