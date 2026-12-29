/* Audio building blocks, see audio.h. SPDX-License-Identifier: Apache-2.0 */
#include <math.h>
#include <string.h>

#include "audio.h"

/* ------------------------------------------------------------ IMA ADPCM */
static const int16_t step_tab[89] = {
	7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
	25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
	88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
	307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
	1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
	3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
	12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const int8_t index_tab[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static int16_t adpcm_step(struct adpcm_state *st, int code)
{
	int step = step_tab[st->index];
	int diff = step >> 3;

	if (code & 4) {
		diff += step;
	}
	if (code & 2) {
		diff += step >> 1;
	}
	if (code & 1) {
		diff += step >> 2;
	}
	int p = st->pred + (code & 8 ? -diff : diff);

	p = p > 32767 ? 32767 : p < -32768 ? -32768 : p;
	st->pred = (int16_t)p;
	int idx = st->index + index_tab[code & 15];

	st->index = (uint8_t)(idx < 0 ? 0 : idx > 88 ? 88 : idx);
	return st->pred;
}

static int adpcm_code(struct adpcm_state *st, int16_t s)
{
	int step = step_tab[st->index];
	int diff = s - st->pred, code = 0;

	if (diff < 0) {
		code = 8;
		diff = -diff;
	}
	if (diff >= step) {
		code |= 4;
		diff -= step;
	}
	if (diff >= step >> 1) {
		code |= 2;
		diff -= step >> 1;
	}
	if (diff >= step >> 2) {
		code |= 1;
	}
	adpcm_step(st, code);	/* track the decoder exactly */
	return code;
}

void adpcm_encode(struct adpcm_state *st, const int16_t *pcm, int n, uint8_t *out)
{
	for (int i = 0; i + 1 < n; i += 2) {
		int lo = adpcm_code(st, pcm[i]);
		int hi = adpcm_code(st, pcm[i + 1]);

		*out++ = (uint8_t)(lo | hi << 4);
	}
}

void adpcm_decode(struct adpcm_state *st, const uint8_t *in, int nbytes, int16_t *out)
{
	for (int i = 0; i < nbytes; i++) {
		*out++ = adpcm_step(st, in[i] & 15);
		*out++ = adpcm_step(st, in[i] >> 4);
	}
}

/* ------------------------------------------------------------------ WAV */
static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

int wav_parse(const uint8_t *buf, size_t len, struct wav_info *w)
{
	memset(w, 0, sizeof(*w));
	if (len < 12 || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) {
		return -1;
	}
	bool fmt = false;

	for (size_t off = 12; off + 8 <= len;) {
		uint32_t sz = le32(buf + off + 4);

		if (!memcmp(buf + off, "fmt ", 4) && off + 8 + 16 <= len) {
			w->format = le16(buf + off + 8);
			w->channels = le16(buf + off + 10);
			w->rate = le32(buf + off + 12);
			w->bits = le16(buf + off + 22);
			fmt = true;
		} else if (!memcmp(buf + off, "data", 4)) {
			w->data_off = (uint32_t)off + 8;
			w->data_len = sz;
			return fmt ? 0 : -1;
		}
		if (sz > len - off - 8) {
			return -1;	/* runs past the header read (or a broken size) */
		}
		off += 8 + sz + (sz & 1);
	}
	return -1;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

void wav_header_pcm16(uint8_t out[44], uint32_t rate, uint32_t n)
{
	memcpy(out, "RIFF", 4);
	put32(out + 4, 36 + n * 2);
	memcpy(out + 8, "WAVEfmt ", 8);
	put32(out + 16, 16);
	put32(out + 20, 1 | 1 << 16);	/* PCM, mono */
	put32(out + 24, rate);
	put32(out + 28, rate * 2);
	put32(out + 32, 2 | 16 << 16);	/* block align 2, 16 bit */
	memcpy(out + 36, "data", 4);
	put32(out + 40, n * 2);
}

/* --------------------------------------------------------------- levels */
int audio_rms_cdb(const int16_t *pcm, int n)
{
	double sum = 0;

	for (int i = 0; i < n; i++) {
		sum += (double)pcm[i] * pcm[i];
	}
	if (n <= 0 || sum <= 0) {
		return -9600;
	}
	double db = 10.0 * log10(sum / n / (32768.0 * 32768.0));

	return (int)(db * 100.0 + (db < 0 ? -0.5 : 0.5));
}

int audio_meter(int cdb)
{
	int v = (cdb + 6000) * 100 / 5000;

	return v < 0 ? 0 : v > 100 ? 100 : v;
}

/* ----------------------------------------------------------------- gain */
void audio_gain_init(struct audio_gain *g, int percent)
{
	g->cur = g->target = percent * 32768 / 100;
	g->step = 0;
}

void audio_gain_set(struct audio_gain *g, int percent, int ms)
{
	g->target = (percent < 0 ? 0 : percent > 100 ? 100 : percent) * 32768 / 100;
	int n = ms * AUDIO_RATE / 1000;

	g->step = n > 0 ? (g->target - g->cur) / n : 0;
	if (g->step == 0) {
		g->cur = g->target;
	}
}

void audio_gain_apply(struct audio_gain *g, int16_t *pcm, int n)
{
	for (int i = 0; i < n; i++) {
		if (g->cur != g->target) {
			g->cur += g->step;
			if ((g->step > 0 && g->cur > g->target) || (g->step < 0 && g->cur < g->target)) {
				g->cur = g->target;
			}
		}
		pcm[i] = (int16_t)((pcm[i] * g->cur) >> 15);
	}
}

bool audio_gain_silent(const struct audio_gain *g)
{
	return g->cur == 0 && g->target == 0;
}

/* ----------------------------------------------------------------- misc */
void audio_tone(int16_t *pcm, int n, int freq, int amp, uint32_t *phase)
{
	uint32_t inc = (uint32_t)((double)freq * 4294967296.0 / AUDIO_RATE);

	for (int i = 0; i < n; i++) {
		pcm[i] = (int16_t)(amp * sinf((float)*phase * (6.28318531f / 4294967296.0f)));
		*phase += inc;
	}
}

/* Odd taps of the half-band filter (Kaiser, beta 6), Q15; the centre tap is
 * 1/2 and the sum of these is exactly 1/4, so the gain at DC is 1.
 */
static const int16_t hb[AUDIO_HB_LEN / 2] = {10378, -3318, 1831, -1150, 750, -489,
					     311,   -189,  107,  -55,   23,  -7};

static int16_t sat16(int32_t v)
{
	return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* Pushes x; returns the window of the last AUDIO_HB_LEN samples, oldest first. */
static const int16_t *hb_push(struct audio_resamp *r, int16_t x)
{
	r->h[r->pos] = r->h[r->pos + AUDIO_HB_LEN] = x;
	r->pos = (r->pos + 1) % AUDIO_HB_LEN;
	return &r->h[r->pos];
}

/* Sum of the odd taps around the middle of the window, Q15. */
static int32_t hb_odd(const int16_t *w)
{
	int32_t acc = 0;

	for (int k = 0; k < AUDIO_HB_LEN / 2; k++) {
		acc += hb[k] * (w[AUDIO_HB_LEN / 2 - 1 - k] + w[AUDIO_HB_LEN / 2 + k]);
	}
	return acc;
}

void audio_up2(struct audio_resamp *r, const int16_t *in, int n, int16_t *out)
{
	for (int i = 0; i < n; i++) {
		const int16_t *w = hb_push(r, in[i]);

		out[2 * i] = w[AUDIO_HB_LEN / 2 - 1];
		out[2 * i + 1] = sat16((hb_odd(w) + (1 << 13)) >> 14);	/* x2 */
	}
}

void audio_down2(struct audio_resamp *r, const int16_t *in, int n, int16_t *out)
{
	for (int i = 0; i < n; i++) {
		int at = r->pos;	/* same ring position for both phases */

		r->c[at] = in[2 * i];
		const int16_t *w = hb_push(r, in[2 * i + 1]);
		/* the even sample halfway through the window, 11 pairs ago */
		int32_t mid = r->c[(at + AUDIO_HB_LEN - (AUDIO_HB_LEN / 2 - 1)) % AUDIO_HB_LEN];

		out[i] = sat16((hb_odd(w) + (mid << 14) + (1 << 14)) >> 15);
	}
}

void audio_highpass(struct audio_hpf *f, int16_t *pcm, int n)
{
	/* b0 (b1 = -2 b0, b2 = b0), a1, a2 of the two sections at 16 kHz */
	static const float k[2][3] = {
		{0.94759363f, -1.89354234f, 0.89683219f},
		{0.97711940f, -1.95254262f, 0.95593497f},
	};

	for (int i = 0; i < n; i++) {
		float x = pcm[i];

		for (int j = 0; j < 2; j++) {
			float y = k[j][0] * x + f->s[j][0];

			f->s[j][0] = -2 * k[j][0] * x - k[j][1] * y + f->s[j][1];
			f->s[j][1] = k[j][0] * x - k[j][2] * y;
			x = y;
		}
		pcm[i] = sat16((int32_t)lrintf(x));
	}
}
