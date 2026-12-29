/*
 * Story engine: sampling, safety filter, sentence splitting. See story.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "story.h"

#include <math.h>
#include <string.h>

/* Words a children's robot must never say. Matched as whole words, case
 * insensitive. Inflections are listed explicitly: stemming would also block
 * innocent words ("diet", "skill").
 */
static const char *const banned[] = {
	"kill", "kills", "killed", "killing", "killer", "murder", "murdered",
	"die", "dies", "died", "dying", "dead", "death", "deaths",
	"blood", "bloody", "bleed", "bleeding",
	"gun", "guns", "shoot", "shoots", "shot", "shooting", "knife", "knives", "sword", "swords",
	"weapon", "weapons", "bomb", "bombs", "stab", "stabbed",
	"hate", "hates", "hated", "hating",
	"stupid", "idiot", "idiots", "dumb", "ugly", "fat", "loser", "shut",
	"hell", "damn", "crap", "sexy", "sex", "naked", "drunk", "beer", "wine", "cigarette",
	"suicide", "corpse", "grave", "skeleton", "devil", "demon", "monster", "monsters",
	"punch", "punched", "slap", "slapped", "beat", "beaten", "hurt", "hurts",
};

static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool is_alpha(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_word_char(char c)
{
	return is_alpha(c) || (c >= '0' && c <= '9');
}

static bool word_eq(const char *w, int len, const char *ref)
{
	int i = 0;

	for (; i < len && ref[i]; i++) {
		if (lower(w[i]) != ref[i]) {
			return false;
		}
	}
	return i == len && ref[i] == 0;
}

bool story_word_banned(const char *w, int len)
{
	/* "monster's", "dead'" (closing quote): judge the word itself */
	if (len > 2 && w[len - 2] == '\'' && lower(w[len - 1]) == 's') {
		len -= 2;
	}
	while (len > 0 && w[len - 1] == '\'') {
		len--;
	}
	for (unsigned i = 0; i < sizeof(banned) / sizeof(banned[0]); i++) {
		if (word_eq(w, len, banned[i])) {
			return true;
		}
	}
	return false;
}

const char *story_end_name(enum story_end e)
{
	static const char *const n[] = {"eos", "length", "cap", "stop", "filter"};

	return (unsigned)e < 5 ? n[e] : "?";
}

/* Theme word or a plain plural of it: cat/cats, box/boxes, puppy/puppies. */
static bool theme_match(const char *w, int len, const char *theme)
{
	int tl = (int)strlen(theme);
	char plural[40];

	if (!theme[0] || tl > 30) {
		return false;
	}
	if (word_eq(w, len, theme)) {
		return true;
	}
	memcpy(plural, theme, tl);
	strcpy(plural + tl, "s");
	if (word_eq(w, len, plural)) {
		return true;
	}
	strcpy(plural + tl, "es");
	if (word_eq(w, len, plural)) {
		return true;
	}
	if (theme[tl - 1] == 'y') {
		strcpy(plural + tl - 1, "ies");
		return word_eq(w, len, plural);
	}
	return false;
}

/* Tokens that are the theme word (or plural) on their own, with or without a
 * leading space, any case: " cat", "Cat", " cats".
 */
static void find_theme_tokens(struct story *st, const char *theme)
{
	const struct story_model *m = st->m;

	st->n_theme_tok = 0;
	for (int id = 0; id < m->vocab_n && theme[0]; id++) {
		const char *b = (const char *)m->vocab_blob + m->vocab_off[id];
		int n = (int)(m->vocab_off[id + 1] - m->vocab_off[id]);
		int s = n > 0 && b[0] == ' ' ? 1 : 0;

		if (n > s && theme_match(b + s, n - s, theme) &&
		    st->n_theme_tok < STORY_MAX_THEME_TOKENS) {
			st->theme_tok[st->n_theme_tok++] = (uint16_t)id;
		}
	}
}

int story_init(struct story *st, const struct story_model *m, uint32_t *mask)
{
	memset(st, 0, sizeof(*st));
	st->m = m;
	st->mask = mask;
	memset(mask, 0, ((m->vocab_n + 31) / 32) * sizeof(uint32_t));
	for (int id = 0; id < m->vocab_n; id++) {
		const unsigned char *b = m->vocab_blob + m->vocab_off[id];
		int n = (int)(m->vocab_off[id + 1] - m->vocab_off[id]);
		bool bad = id != m->eos && n == 0;	/* other special tokens */

		for (int i = 0; i < n && !bad; i++) {
			bad = b[i] >= 0x80 || (b[i] < 0x20 && b[i] != '\n');
		}
		if (!bad) {
			int s = n > 0 && b[0] == ' ' ? 1 : 0;
			bool alpha = n > s;

			for (int i = s; i < n; i++) {
				alpha &= is_alpha((char)b[i]);
			}
			bad = alpha && story_word_banned((const char *)b + s, n - s);
		}
		if (bad) {
			mask[id / 32] |= 1u << (id % 32);
			st->masked++;
		}
	}
	return st->masked;
}

/* --------------------------------------------------------------- sampling */
static uint32_t rng_next(uint32_t *s)
{
	uint32_t x = *s;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}

static int sample(const struct story *st, const float *logits, const uint16_t *bans, int nb,
		  const struct story_params *p, float bias, uint32_t *rng)
{
	int k = p->top_k < 1 ? 1 : (p->top_k > STORY_MAX_K ? STORY_MAX_K : p->top_k);
	int idx[STORY_MAX_K], n = 0;
	float val[STORY_MAX_K];

	for (int v = 0; v < st->m->vocab_n; v++) {
		float x = logits[v];

		if (n == k && x <= val[n - 1]) {
			continue;
		}
		if (st->mask[v / 32] >> (v % 32) & 1) {
			continue;
		}
		bool skip = false;

		for (int i = 0; i < nb; i++) {
			skip |= bans[i] == v;
		}
		if (skip) {
			continue;
		}
		int j = n < k ? n++ : n - 1;

		while (j > 0 && val[j - 1] < x) {
			val[j] = val[j - 1];
			idx[j] = idx[j - 1];
			j--;
		}
		val[j] = x;
		idx[j] = v;
	}
	/* Theme bias: only raises logits, so top-k of the biased logits is the
	 * unbiased top-k with each theme token moved up or added.
	 */
	for (int t = 0; t < st->n_theme_tok && bias != 0.f; t++) {
		int v = st->theme_tok[t], j = 0;
		float x = logits[v] + bias;
		bool skip = st->mask[v / 32] >> (v % 32) & 1;

		for (int i = 0; i < nb; i++) {
			skip |= bans[i] == v;
		}
		if (skip) {
			continue;
		}
		while (j < n && idx[j] != v) {
			j++;
		}
		if (j == n) {
			if (n == k && x <= val[n - 1]) {
				continue;
			}
			j = n < k ? n++ : n - 1;
		}
		while (j > 0 && val[j - 1] < x) {
			val[j] = val[j - 1];
			idx[j] = idx[j - 1];
			j--;
		}
		val[j] = x;
		idx[j] = v;
	}
	if (n == 0) {
		return st->m->eos;
	}
	if (n == 1 || p->temperature <= 0.f) {
		return idx[0];
	}
	float w[STORY_MAX_K], sum = 0.f, inv_t = 1.f / p->temperature;

	for (int i = 0; i < n; i++) {
		w[i] = expf((val[i] - val[0]) * inv_t);
		sum += w[i];
	}
	float u = (float)(rng_next(rng) >> 8) * (1.f / 16777216.f) * sum;

	for (int i = 0; i < n - 1; i++) {
		u -= w[i];
		if (u < 0.f) {
			return idx[i];
		}
	}
	return idx[n - 1];
}

/* ---------------------------------------------------------------- parsing */
struct run {
	struct story *st;
	const struct story_params *p;
	const struct story_sink *sink;
	struct story_result *res;
	const char *theme;
	int n_tok, len;		/* tokens and text bytes kept */
	int n_prompt, gen_off;	/* prompt tokens; text offset where generation starts */
	int word_off, word_tok;	/* current word start, or -1 */
	int sent_off;		/* start of the sentence being built */
	int pend, pend_end;	/* sentence end seen (see scan); text end of that sentence */
	int w_pend, w_pend_end;	/* pend state just before the current word began */
	int words_pending, hits_pending;	/* counted when their sentence is emitted */
	int words_seen, last_hit;	/* generated words so far; index of the last theme use */
	bool length_done;
};

static void emit(struct run *r, int end)
{
	struct story *st = r->st;
	int n = 0;
	bool space = false;

	for (int i = r->sent_off; i < end; i++) {
		char c = st->text[i] == '\n' ? ' ' : st->text[i];

		if (c == ' ') {
			space = n > 0;
			continue;
		}
		if (space) {
			st->sent[n++] = ' ';
			space = false;
		}
		st->sent[n++] = c;
	}
	st->sent[n] = 0;
	r->sent_off = end;
	r->pend = 0;
	if (n == 0) {
		return;
	}
	for (int i = 0; i < n; i++) {
		r->res->hash = (r->res->hash ^ (uint8_t)st->sent[i]) * 16777619u;
	}
	r->res->hash = (r->res->hash ^ '\n') * 16777619u;
	r->res->words += r->words_pending;
	r->res->theme_hits += r->hits_pending;
	r->words_pending = r->hits_pending = 0;
	if (r->sink && r->sink->on_sentence) {
		r->sink->on_sentence(r->sink->ctx, st->sent, n, r->res->sentences);
	}
	r->res->sentences++;
	if (r->res->words >= r->p->max_words) {
		r->length_done = true;
	}
}

/* Feeds the bytes of the last token through the word/sentence scanner.
 * Returns the token index to rewind to, or -1.
 */
static int scan(struct run *r, int from)
{
	struct story *st = r->st;

	for (int o = from; o < r->len; o++) {
		char c = st->text[o];

		if (is_word_char(c) || (c == '\'' && r->word_off >= 0)) {
			if (r->word_off < 0) {
				r->w_pend = r->pend;
				r->w_pend_end = r->pend_end;
				if (r->pend) {
					/* Split only if the next word starts a sentence:
					 * '"Yes!" she said.' stays one sentence.
					 */
					if (!(c >= 'a' && c <= 'z')) {
						emit(r, r->pend_end);	/* next starts at pend_end */
						r->w_pend = 0;	/* already emitted */
					}
					r->pend = 0;
				}
				r->word_off = o;
				r->word_tok = r->n_tok - 1;
			}
			continue;
		}
		if (r->word_off >= 0) {
			int wl = o - r->word_off;
			const char *w = st->text + r->word_off;

			if (r->word_tok >= r->n_prompt && story_word_banned(w, wl)) {
				return r->word_tok;
			}
			if (r->word_off >= r->gen_off) {
				bool hit = theme_match(w, wl, r->theme);

				r->words_pending++;
				r->hits_pending += hit;
				r->words_seen++;
				if (hit) {
					r->last_hit = r->words_seen;
				}
			}
			r->word_off = -1;
		}
		/* pend: 1 = right after . ! ?, 2 = whitespace since then */
		if (c == '.' || c == '!' || c == '?') {
			r->pend = 1;
			r->pend_end = o + 1;
		} else if (r->pend == 1 && (c == '"' || c == '\'' || c == ')')) {
			r->pend_end = o + 1;	/* closing quote belongs to this sentence */
		} else if (r->pend && (c == ' ' || c == '\n')) {
			r->pend = 2;
		} else if (r->pend == 2 && (c == '"' || c == '\'' || c == '(')) {
			/* opening quote of the next sentence */
		} else if (r->pend) {
			r->pend = 0;	/* "Wow!", said ... */
		}
	}
	return -1;
}

/* Appends token t; returns the rewind target or -1. */
static int push(struct run *r, int t)
{
	struct story *st = r->st;
	const struct story_model *m = st->m;
	int n = (int)(m->vocab_off[t + 1] - m->vocab_off[t]);
	int from = r->len;

	if (r->len + n >= STORY_TEXT_MAX) {
		n = 0;	/* cannot happen within STORY_MAX_TOKENS tokens of <= 7 bytes */
	}
	st->tok[r->n_tok] = (uint16_t)t;
	st->off[r->n_tok] = (uint16_t)r->len;
	r->n_tok++;
	memcpy(st->text + r->len, m->vocab_blob + m->vocab_off[t], n);
	r->len += n;
	return scan(r, from);
}

int story_run(struct story *st, const struct story_params *p, const uint16_t *prompt, int n_prompt,
	      const char *theme, const struct story_sink *sink, struct story_result *res)
{
	const struct story_model *m = st->m;
	struct run r = {.st = st, .p = p, .sink = sink, .res = res, .theme = theme ? theme : "",
			.word_off = -1, .n_prompt = n_prompt,
			.gen_off = STORY_TEXT_MAX, .last_hit = -1000};	/* prompt words are not counted */
	int cap = p->max_tokens;
	uint32_t rng = p->seed ? p->seed : 0x9e3779b9u;
	uint16_t bans[STORY_MAX_BANS];
	int nb = 0, ban_pos = -1;
	const float *logits = NULL;

	memset(res, 0, sizeof(*res));
	res->hash = 2166136261u;
	find_theme_tokens(st, r.theme);
	if (cap > m->seq_len) {
		cap = m->seq_len;
	}
	if (cap > STORY_MAX_TOKENS) {
		cap = STORY_MAX_TOKENS;
	}
	if (n_prompt < 1 || n_prompt >= cap) {
		res->end = STORY_END_CAP;
		return -1;
	}
	for (int i = 0; i < n_prompt; i++) {
		if (sink && sink->should_stop && sink->should_stop(sink->ctx)) {
			res->end = STORY_END_STOP;
			return 0;
		}
		push(&r, prompt[i]);
		logits = m->forward(m->ctx, prompt[i], i);
		if (!logits) return -1;
		res->steps++;
	}
	r.gen_off = r.len;

	for (;;) {
		if (sink && sink->should_stop && sink->should_stop(sink->ctx)) {
			res->end = STORY_END_STOP;
			break;
		}
		if (r.n_tok >= cap) {
			res->end = STORY_END_CAP;
			break;
		}
		float bias = r.words_seen - r.last_hit >= p->theme_gap ? p->theme_bias : 0.f;
		int t = sample(st, logits, bans, ban_pos == r.n_tok ? nb : 0, p, bias, &rng);

		if (t == m->eos) {
			res->end = STORY_END_EOS;
			break;
		}
		int back = push(&r, t);

		if (back >= 0) {
			/* Banned word: rewind to its first token and resample there. */
			if (ban_pos != back) {
				ban_pos = back;
				nb = 0;
			}
			if (nb == STORY_MAX_BANS) {
				res->end = STORY_END_FILTER;
				break;
			}
			bans[nb++] = st->tok[back];
			r.n_tok = back;
			r.len = st->off[back];
			r.word_off = -1;
			r.pend = r.w_pend;	/* as it was before the banned word */
			r.pend_end = r.w_pend_end;
			if (r.sent_off > r.len) {
				r.sent_off = r.len;
			}
			res->rewinds++;
			logits = m->forward(m->ctx, st->tok[back - 1], back - 1);
			if (!logits) return -1;
			res->steps++;
			continue;
		}
		if (r.length_done) {
			res->end = STORY_END_LENGTH;
			break;
		}
		logits = m->forward(m->ctx, t, r.n_tok - 1);
		if (!logits) return -1;
		res->steps++;
	}
	if (res->end != STORY_END_STOP && r.pend) {
		emit(&r, r.pend_end);	/* last sentence; an unfinished one is dropped */
	}
	res->tokens = r.n_tok - n_prompt;
	return 0;
}
