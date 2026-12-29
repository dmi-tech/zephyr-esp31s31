/* Offline speech from the voice pack, see tts.h. SPDX-License-Identifier: Apache-2.0 */
#include <stdlib.h>
#include <string.h>

#include "tts.h"

static uint32_t rd32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

int vpk_open(struct vpk *p, const struct vpk_io *io)
{
	uint8_t h[16];

	memset(p, 0, sizeof(*p));
	p->io = *io;
	if (io->read(io->ctx, 0, h, 16) != 16 || memcmp(h, "VPK1", 4)) {
		return -1;
	}
	p->count = rd32(h + 4);
	p->rate = rd32(h + 8);
	uint32_t ioff = rd32(h + 12);

	if (p->count == 0 || p->count > 100000 || ioff != 16 || p->rate != AUDIO_RATE) {
		return -1;
	}
	p->index = malloc(p->count * sizeof(struct vpk_entry));
	if (!p->index) {
		return -2;
	}
	/* on disk the entries have the same 24-byte layout */
	uint32_t n = p->count * 24;

	if (io->read(io->ctx, ioff, p->index, n) != (int)n) {
		vpk_close(p);
		return -1;
	}
	uint64_t end = (uint64_t)ioff + n;
	for (uint32_t i = 0; i < p->count; i++) {
		uint8_t *e = (uint8_t *)&p->index[i];

		if (!e[0] || !memchr(e, 0, VPK_WORD_MAX) ||
		    (i && strcmp(p->index[i-1].word, (const char *)e) >= 0)) {
			vpk_close(p);
			return -1;
		}
		p->index[i].off = rd32(e + 16);
		p->index[i].samples = rd32(e + 20);
		if (p->index[i].off < end || !p->index[i].samples) {
			vpk_close(p);
			return -1;
		}
		end = (uint64_t)p->index[i].off + 4 + ((uint64_t)p->index[i].samples + 1) / 2;
		if (end > UINT32_MAX) {
			vpk_close(p);
			return -1;
		}
	}
	return 0;
}

void vpk_close(struct vpk *p)
{
	free(p->index);
	p->index = NULL;
	p->count = 0;
}

const struct vpk_entry *vpk_find(const struct vpk *p, const char *word)
{
	if (!p || !p->index) {
		return NULL;
	}
	uint32_t lo = 0, hi = p->count;

	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		int c = strncmp(word, p->index[mid].word, VPK_WORD_MAX);

		if (c == 0) {
			return &p->index[mid];
		}
		if (c < 0) {
			hi = mid;
		} else {
			lo = mid + 1;
		}
	}
	return NULL;
}

int tts_key(const char *tok, int len, char *key, int *pause_ms)
{
	int n = 0;

	*pause_ms = TTS_GAP_MS;
	for (int i = 0; i < len; i++) {
		char c = tok[i];

		if (c >= 'A' && c <= 'Z') {
			c = (char)(c - 'A' + 'a');
		}
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			if (n < VPK_WORD_MAX - 1) {
				key[n++] = c;
			}
		} else if (c == '\'' && n > 0 && i + 1 < len && tok[i + 1] != '"' &&
			   tok[i + 1] != '\'') {
			if (n < VPK_WORD_MAX - 1) {
				key[n++] = c;	/* it's, don't */
			}
		} else if (c == ',' || c == ';' || c == ':') {
			*pause_ms = TTS_COMMA_MS;
		} else if (c == '.' || c == '!' || c == '?') {
			*pause_ms = TTS_STOP_MS;
		}
	}
	key[n] = 0;
	return n;
}

/* Entry of key with a variant mark ('.', or 0 for none); "it's" -> "its". */
static const struct vpk_entry *lookup(const struct vpk *p, const char *key, char mark)
{
	char k[VPK_WORD_MAX + 1];
	const struct vpk_entry *e = NULL;

	for (int strip = 0; strip < 2 && !e; strip++) {
		int m = 0;

		for (const char *c = key; *c; c++) {
			if (!strip || *c != '\'') {
				k[m++] = *c;
			}
		}
		if (mark) {
			k[m++] = mark;
		}
		k[m] = 0;
		e = m < VPK_WORD_MAX ? vpk_find(p, k) : NULL;
	}
	return e;
}

/* What is said next: one word, or a whole clause that the pack has. */
struct piece {
	const struct vpk_entry *e;	/* NULL: nothing to say, or missing */
	int end;			/* text position behind it */
	int words;			/* space-separated tokens */
	bool keyed;			/* has letters: missing if e is NULL */
	int pause;			/* ms after it */
};

static int token_end(const char *s, int i)
{
	while (s[i] && s[i] != ' ') {
		i++;
	}
	return i;
}

static int skip_spaces(const char *s, int i)
{
	while (s[i] == ' ') {
		i++;
	}
	return i;
}

static const struct vpk_entry *clause_at(const struct vpk *p, const char *s, int pos,
					 struct piece *out)
{
	static const char hex[] = "0123456789abcdef";
	char key[VPK_WORD_MAX], name[10] = "#";
	uint32_t h = 2166136261u;
	int words = 0, pause = 0;

	while (s[pos] && pause < TTS_COMMA_MS) {
		int end = token_end(s, pos);
		int n = tts_key(&s[pos], end - pos, key, &pause);

		if (n == 0) {
			return NULL;
		}
		if (words++) {
			h = (h ^ ' ') * 16777619u;
		}
		for (int i = 0; i < n; i++) {
			h = (h ^ (uint8_t)key[i]) * 16777619u;
		}
		out->end = end;
		pos = skip_spaces(s, end);
	}
	if (words < 2) {
		return NULL;
	}
	for (int i = 0; i < 8; i++) {
		name[1 + i] = hex[(h >> (28 - 4 * i)) & 15];
	}
	name[9] = 0;
	out->words = words;
	out->pause = pause;
	return vpk_find(p, name);
}

/* pos: start of a token. clause: pos starts a clause. */
static struct piece piece_at(const struct vpk *p, const char *s, int pos, bool clause)
{
	struct piece c = {0};
	char key[VPK_WORD_MAX];

	if (clause) {
		c.keyed = true;
		c.e = clause_at(p, s, pos, &c);
		if (c.e) {
			return c;
		}
	}
	c.end = token_end(s, pos);
	c.words = 1;
	c.keyed = tts_key(&s[pos], c.end - pos, key, &c.pause) > 0;
	if (!c.keyed) {
		return c;
	}
	bool last = !s[skip_spaces(s, c.end)];

	if (last || c.pause >= TTS_COMMA_MS) {
		c.e = lookup(p, key, '.');
	}
	if (!c.e) {
		c.e = lookup(p, key, 0);
	}
	return c;
}

void tts_begin(struct tts *t, const struct vpk *pack, const char *text,
	       void (*on_word)(void *ctx, int word, uint32_t sample), void *ctx)
{
	memset(t, 0, sizeof(*t));
	t->pack = pack;
	strncpy(t->text, text, TTS_TEXT_MAX - 1);
	t->on_word = on_word;
	t->ctx = ctx;
}

/* Sets up the next piece (clip and/or silence). Returns false at the end. */
static bool next_piece(struct tts *t, uint32_t at)
{
	int start = skip_spaces(t->text, t->pos);

	if (!t->text[start]) {
		return false;
	}
	struct piece c = piece_at(t->pack, t->text, start, !t->inside);

	t->pos = c.end;
	t->inside = c.pause < TTS_COMMA_MS;
	t->st.words += c.words;
	t->clip = NULL;
	t->clip_left = 0;
	t->silence = (uint32_t)c.pause * AUDIO_RATE / 1000;
	if (c.e) {
		uint8_t h[4];

		if (t->pack->io.read(t->pack->io.ctx, c.e->off, h, 4) == 4 && h[2] <= 88) {
			t->ad.pred = (int16_t)(h[0] | h[1] << 8);
			t->ad.index = h[2];
			t->clip = c.e;
			t->clip_left = c.e->samples;
			t->clip_off = c.e->off + 4;
			t->have_carry = false;
			t->st.spoken += c.words;
		} else {
			t->st.missing += c.words;
		}
	} else if (c.keyed) {
		t->st.missing++;
		t->silence += (uint32_t)TTS_MISSING_MS * AUDIO_RATE / 1000;
	}
	/* the words of a clause share its time by their length */
	for (int i = 0, p = start; i < c.words; i++) {
		if (t->on_word) {
			t->on_word(t->ctx, t->word, at + (uint32_t)((uint64_t)t->clip_left *
					(uint32_t)(p - start) / (uint32_t)(c.end - start)));
		}
		t->word++;
		p = skip_spaces(t->text, token_end(t->text, p));
	}
	return true;
}

int tts_read(struct tts *t, int16_t *out, int n)
{
	int got = 0;

	while (got < n && !t->done) {
		if (t->clip_left > 0) {
			if (t->have_carry) {
				out[got++] = t->carry;
				t->have_carry = false;
				t->clip_left--;
				continue;
			}
			uint8_t buf[128];
			uint32_t want = (uint32_t)(n - got + 1) / 2;
			uint32_t left_bytes = (t->clip_left + 1) / 2;

			want = want > sizeof(buf) ? sizeof(buf) : want;
			want = want > left_bytes ? left_bytes : want;
			int r = t->pack->io.read(t->pack->io.ctx, t->clip_off, buf, want);

			if (r <= 0) {
				t->st.missing++;
				t->clip_left = 0;	/* read error: skip the rest */
				continue;
			}
			t->clip_off += (uint32_t)r;
			for (int i = 0; i < r; i++) {
				int16_t pair[2];

				adpcm_decode(&t->ad, &buf[i], 1, pair);
				for (int k = 0; k < 2 && t->clip_left > 0; k++) {
					if (got < n) {
						out[got++] = pair[k];
					} else {
						t->carry = pair[k];
						t->have_carry = true;
						break;
					}
					t->clip_left--;
				}
				if (t->have_carry) {
					break;
				}
			}
			continue;
		}
		if (t->silence > 0) {
			uint32_t k = t->silence < (uint32_t)(n - got) ? t->silence : (uint32_t)(n - got);

			memset(&out[got], 0, k * 2);
			got += (int)k;
			t->silence -= k;
			continue;
		}
		if (!next_piece(t, t->st.samples + (uint32_t)got)) {
			t->done = true;
		}
	}
	t->st.samples += (uint32_t)got;
	return got;
}

/* Avoid playing a sentence with holes when the SD dictionary is incomplete. */
bool tts_covers(const struct vpk *pack, const char *text)
{
	bool inside = false;
	bool found = false;

	if (!pack || !text || strlen(text) >= TTS_TEXT_MAX) return false;
	for (int i = skip_spaces(text, 0); text[i];) {
		struct piece c = piece_at(pack, text, i, !inside);
		if (c.keyed && !c.e) return false;
		if (c.e) found = true;
		inside = c.pause < TTS_COMMA_MS;
		i = skip_spaces(text, c.end);
	}
	return found;
}

uint32_t tts_length_ms(const struct vpk *pack, const char *text)
{
	uint64_t n = 0;
	bool inside = false;

	for (int i = skip_spaces(text, 0); text[i];) {
		struct piece c = piece_at(pack, text, i, !inside);

		n += (uint32_t)c.pause * AUDIO_RATE / 1000;
		if (c.e) {
			n += c.e->samples;
		} else if (c.keyed) {
			n += TTS_MISSING_MS * AUDIO_RATE / 1000;
		}
		inside = c.pause < TTS_COMMA_MS;
		i = skip_spaces(text, c.end);
	}
	return (uint32_t)(n * 1000 / AUDIO_RATE);
}
