/* Card reader, see vision.h. SPDX-License-Identifier: Apache-2.0 */
#include <stdlib.h>
#include <string.h>

#include "quirc.h"
#include "vision.h"

static const char *const MODES[4] = {"story", "cards", "repeat", "quiz"};

int vision_init(struct vision *v, int w, int h, int (*find_word)(const char *word))
{
	memset(v, 0, sizeof(*v));
	v->q = quirc_new();
	v->qz = quirc_new();
	v->gray = malloc((size_t)w * h);
	if (!v->q || !v->qz || !v->gray || quirc_resize(v->q, w, h) < 0 ||
	    quirc_resize(v->qz, VISION_ZOOM_MAX, VISION_ZOOM_MAX) < 0) {
		vision_free(v);
		return -1;
	}
	v->w = w;
	v->h = h;
	v->find_word = find_word;
	return 0;
}

void vision_free(struct vision *v)
{
	if (v->q) {
		quirc_destroy(v->q);
	}
	if (v->qz) {
		quirc_destroy(v->qz);
	}
	free(v->gray);
	v->q = v->qz = NULL;
	v->gray = NULL;
}

uint8_t *vision_image(struct vision *v)
{
	return v->gray;
}

void vision_parse(const char *payload, int len, int (*find_word)(const char *word),
		  struct vision_card *out)
{
	memset(out, 0, sizeof(*out));
	out->kind = VK_UNKNOWN;
	out->index = -1;
	if (len < 0) {
		len = (int)strlen(payload);
	}
	if (len >= VISION_TEXT_MAX) {
		return;
	}
	memcpy(out->text, payload, len);
	out->text[len] = 0;
	/* printable ASCII only */
	for (int i = 0; i < len; i++) {
		if (out->text[i] < 32 || out->text[i] > 126) {
			return;
		}
	}
	if (len < 3 || out->text[1] != ':') {
		return;
	}
	const char *arg = &out->text[2];

	if (out->text[0] == 'W' && find_word) {
		int i = find_word(arg);

		if (i >= 0) {
			out->kind = VK_WORD;
			out->index = i;
		}
	} else if (out->text[0] == 'M') {
		if (!strcmp(arg, "menu")) {
			out->kind = VK_MENU;
			return;
		}
		for (int i = 0; i < 4; i++) {
			if (!strcmp(arg, MODES[i])) {
				out->kind = VK_MODE;
				out->index = i;
			}
		}
	}
}

/* quirc_flip() without its 4 KB of stack: the vision thread has 4 KB in all.
 * Transposes the grid in place, bit i = row * size + column.
 */
static void flip_code(struct quirc_code *code)
{
	uint8_t *b = code->cell_bitmap;

	for (int y = 0; y < code->size; y++) {
		for (int x = y + 1; x < code->size; x++) {
			int i = y * code->size + x, j = x * code->size + y;

			if (((b[i >> 3] >> (i & 7)) ^ (b[j >> 3] >> (j & 7))) & 1) {
				b[i >> 3] ^= (uint8_t)(1 << (i & 7));
				b[j >> 3] ^= (uint8_t)(1 << (j & 7));
			}
		}
	}
}

/* Decodes code, or a mirrored one. */
static int decode_code(struct quirc_code *code, struct quirc_data *data)
{
	quirc_decode_error_t err = quirc_decode(code, data);

	if (err == QUIRC_ERROR_DATA_ECC) {
		/* mirrored image (camera seen from the front) */
		flip_code(code);
		err = quirc_decode(code, data);
	}
	return (int)err;
}

/* Second try: the area of a code that did not decode, scaled up 2x
 * (bilinear) into a white VISION_ZOOM_MAX square, through its own quirc.
 * Small codes (2.5..6 pixels per module on QVGA) often fail the data check
 * because the sampling grid lands between modules; at 2x they decode.
 */
static int decode_zoomed(struct vision *v, const struct quirc_code *c, struct quirc_code *code,
			 struct quirc_data *data)
{
	int x0 = v->w, y0 = v->h, x1 = 0, y1 = 0;

	for (int i = 0; i < 4; i++) {
		x0 = c->corners[i].x < x0 ? c->corners[i].x : x0;
		y0 = c->corners[i].y < y0 ? c->corners[i].y : y0;
		x1 = c->corners[i].x > x1 ? c->corners[i].x : x1;
		y1 = c->corners[i].y > y1 ? c->corners[i].y : y1;
	}
	/* quiet zone: a quarter of the code on each side */
	int m = ((x1 - x0) + (y1 - y0)) / 8 + 2;

	x0 = x0 - m < 0 ? 0 : x0 - m;
	y0 = y0 - m < 0 ? 0 : y0 - m;
	x1 = x1 + m >= v->w ? v->w - 1 : x1 + m;
	y1 = y1 + m >= v->h ? v->h - 1 : y1 + m;
	int cw = x1 - x0 + 1, ch = y1 - y0 + 1;

	if (cw * VISION_ZOOM > VISION_ZOOM_MAX || ch * VISION_ZOOM > VISION_ZOOM_MAX || cw < 8 ||
	    ch < 8) {
		return -1;
	}
	uint8_t *z = quirc_begin(v->qz, NULL, NULL);
	const uint8_t *g = v->gray;

	memset(z, 255, VISION_ZOOM_MAX * VISION_ZOOM_MAX);
	for (int y = 0; y < ch * VISION_ZOOM; y++) {
		/* source position in 1/256 pixel, pixel centres aligned */
		int sy = ((2 * y + 1) * 256 / (2 * VISION_ZOOM)) - 128;
		int iy = sy < 0 ? 0 : sy >> 8, fy = sy < 0 ? 0 : sy & 255;
		int iy1 = iy + 1 < ch ? iy + 1 : iy;
		uint8_t *o = &z[y * VISION_ZOOM_MAX];

		for (int x = 0; x < cw * VISION_ZOOM; x++) {
			int sx = ((2 * x + 1) * 256 / (2 * VISION_ZOOM)) - 128;
			int ix = sx < 0 ? 0 : sx >> 8, fx = sx < 0 ? 0 : sx & 255;
			int ix1 = ix + 1 < cw ? ix + 1 : ix;
			const uint8_t *r0 = &g[(y0 + iy) * v->w + x0], *r1 = &g[(y0 + iy1) * v->w + x0];
			int top = r0[ix] * (256 - fx) + r0[ix1] * fx;
			int bot = r1[ix] * (256 - fx) + r1[ix1] * fx;

			o[x] = (uint8_t)((top * (256 - fy) + bot * fy) >> 16);
		}
	}
	quirc_end(v->qz);
	for (int i = 0; i < quirc_count(v->qz); i++) {
		quirc_extract(v->qz, i, code);
		if (decode_code(code, data) == 0) {
			return 0;
		}
	}
	return -1;
}

int vision_decode(struct vision *v, struct vision_card *out, int max)
{
	static struct quirc_code code, zcode;	/* ~4 KB each: keep them off the stack */
	static struct quirc_data data;
	int n = 0;

	memcpy(quirc_begin(v->q, NULL, NULL), v->gray, (size_t)v->w * v->h);
	quirc_end(v->q);
	int grids = quirc_count(v->q);

	v->st.grids += grids;
	for (int i = 0; i < grids && n < max; i++) {
		quirc_extract(v->q, i, &code);
		int err = decode_code(&code, &data);

		if (err) {
			if (decode_zoomed(v, &code, &zcode, &data) != 0) {
				v->st.errors++;
				v->st.err = err;
				continue;
			}
			v->st.zoomed++;
		}
		v->st.decoded++;
		vision_parse((const char *)data.payload, data.payload_len, v->find_word, &out[n++]);
	}
	return n;
}

void vision_gray_from_yuyv(uint8_t *dst, const uint8_t *src, int w, int h, int scale)
{
	if (scale == 2) {
		for (int y = 0; y + 1 < h; y += 2) {
			const uint8_t *r0 = src + y * w * 2, *r1 = r0 + w * 2;

			for (int x = 0; x + 1 < w; x += 2) {
				*dst++ = (uint8_t)((r0[x * 2] + r0[x * 2 + 2] + r1[x * 2] +
						    r1[x * 2 + 2] + 2) >> 2);
			}
		}
		return;
	}
	for (int i = 0; i < w * h; i++) {
		dst[i] = src[i * 2];	/* Y0 U Y1 V: luma on even bytes */
	}
}

static inline unsigned luma565(uint16_t p)
{
	unsigned r = (p >> 11) << 3, g = ((p >> 5) & 63) << 2, b = (p & 31) << 3;

	return (r * 77 + g * 150 + b * 29) >> 8;
}

void vision_gray_from_rgb565(uint8_t *dst, const uint16_t *src, int w, int h, int scale,
			     bool swap)
{
	for (int y = 0; y + scale - 1 < h; y += scale) {
		for (int x = 0; x + scale - 1 < w; x += scale) {
			unsigned sum = 0;

			for (int dy = 0; dy < scale; dy++) {
				for (int dx = 0; dx < scale; dx++) {
					uint16_t p = src[(y + dy) * w + x + dx];

					if (swap) {
						p = (uint16_t)((p >> 8) | (p << 8));
					}
					sum += luma565(p);
				}
			}
			*dst++ = (uint8_t)(sum / (unsigned)(scale * scale));
		}
	}
}

/* ---------------------------------------------------------------- tracker */
static bool same(const struct vision_card *a, const struct vision_card *b)
{
	return a->kind == b->kind && !strcmp(a->text, b->text);
}

void vision_track_init(struct vision_track *t)
{
	memset(t, 0, sizeof(*t));
}

void vision_track_resume(struct vision_track *t, uint32_t now_ms)
{
	t->count = 0;
	t->last_seen_ms = now_ms;
}

bool vision_track_feed(struct vision_track *t, const struct vision_card *card, uint32_t now_ms,
		       struct vision_card *out)
{
	bool in_view = card && card->kind != VK_NONE && t->have_reported &&
		       same(card, &t->reported);

	/* judged on a frame without the card: a long gap between two reads may
	 * be just a few slow frames that missed it
	 */
	if (t->have_reported && !in_view && now_ms - t->last_seen_ms >= VISION_GONE_MS) {
		t->have_reported = false;	/* it left: may be reported again */
	}
	if (t->count > 0 && now_ms - t->seen_ms > VISION_HOLD_MS) {
		t->count = 0;
	}
	if (!card || card->kind == VK_NONE) {
		return false;
	}
	if (in_view) {
		t->last_seen_ms = now_ms;	/* still in view */
		t->count = 0;
		return false;
	}
	if (t->count > 0 && same(card, &t->seen)) {
		t->count++;
	} else {
		t->seen = *card;
		t->count = 1;
	}
	t->seen_ms = now_ms;
	if (t->count < VISION_STABLE_FRAMES) {
		return false;
	}
	t->count = 0;
	t->reported = *card;
	t->have_reported = true;
	t->last_seen_ms = now_ms;
	*out = *card;
	return true;
}
