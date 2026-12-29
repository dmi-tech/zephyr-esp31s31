/* Synthetic camera frames, see testframe.h. SPDX-License-Identifier: Apache-2.0 */
#include <math.h>
#include <string.h>

#include "testcards.h"
#include "testframe.h"

static uint32_t xs(uint32_t *s)
{
	uint32_t x = *s ? *s : 1;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}

static int module_at(const struct testcard *c, int mx, int my)
{
	if (mx < 0 || my < 0 || mx >= c->size || my >= c->size) {
		return 0;	/* quiet zone */
	}
	return c->bits[my * ((c->size + 7) / 8) + (mx >> 3)] >> (7 - (mx & 7)) & 1;
}

const char *testframe_draw(uint8_t *img, int w, int h, const struct testframe_params *p)
{
	const struct testcard *c = p->card >= 0 && p->card < TESTCARD_N ? &TESTCARDS[p->card] : NULL;
	float a = p->angle_deg * 3.14159265f / 180.0f, ca = cosf(a), sa = sinf(a);
	/* card = QR plus a 4-module quiet zone plus 2 modules of paper margin */
	float half = c ? (c->size / 2.0f + 6.0f) * p->module_px : 0;
	uint32_t s = p->seed;

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			/* light falls off from the top-left corner */
			int v = p->bg_hi - (p->bg_hi - p->bg_lo) * (x + y) / (w + h);

			if (c) {
				/* the sensor averages light over the pixel: 4x4 samples */
				int sum = 0, n_in = 0;

				for (int sy = 0; sy < 4; sy++) {
					for (int sx = 0; sx < 4; sx++) {
						float dx = x + (sx + 0.5f) / 4 - p->cx;
						float dy = y + (sy + 0.5f) / 4 - p->cy;
						float u = dx * ca + dy * sa, t = -dx * sa + dy * ca;

						if (fabsf(u) < half && fabsf(t) < half) {
							float mx = u / p->module_px + c->size / 2.0f;
							float my = t / p->module_px + c->size / 2.0f;

							/* paper keeps a little of the light falloff */
							sum += module_at(c, (int)floorf(mx), (int)floorf(my))
								       ? p->ink
								       : p->paper - (p->bg_hi - v) / 4;
							n_in++;
						}
					}
				}
				if (n_in) {
					v = (sum + v * (16 - n_in)) / 16;
				}
			}
			img[y * w + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
		}
	}
	if (p->blur > 0) {
		/* separable box blur, in place with a one-row/column history */
		int r = p->blur;
		uint8_t line[640];

		for (int y = 0; y < h && w <= 640; y++) {
			uint8_t *row = &img[y * w];

			memcpy(line, row, w);
			for (int x = 0; x < w; x++) {
				int sum = 0, n = 0;

				for (int k = -r; k <= r; k++) {
					if (x + k >= 0 && x + k < w) {
						sum += line[x + k];
						n++;
					}
				}
				row[x] = (uint8_t)(sum / n);
			}
		}
		for (int x = 0; x < w && h <= 640; x++) {
			for (int y = 0; y < h; y++) {
				line[y] = img[y * w + x];
			}
			for (int y = 0; y < h; y++) {
				int sum = 0, n = 0;

				for (int k = -r; k <= r; k++) {
					if (y + k >= 0 && y + k < h) {
						sum += line[y + k];
						n++;
					}
				}
				img[y * w + x] = (uint8_t)(sum / n);
			}
		}
	}
	if (p->noise > 0) {
		for (int i = 0; i < w * h; i++) {
			int v = img[i] + (int)(xs(&s) % (2 * p->noise + 1)) - p->noise;

			img[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
		}
	}
	return c ? c->payload : "";
}

void testframe_params_k(struct testframe_params *p, int k, int w, int h)
{
	uint32_t s = 0x9e3779b9u ^ (uint32_t)k * 2654435761u;

	memset(p, 0, sizeof(*p));
	/* every 8th frame has no card */
	p->card = k % 8 == 7 ? -1 : k % TESTCARD_N;
	/* Design envelope of the cards (README): QR version 1 (21 modules) at
	 * 4.0..6.0 pixels per module on QVGA, i.e. 84..126 px without the quiet
	 * zone, held within +-25 degrees of upright, fully in the frame.
	 */
	p->module_px = 4.0f + (xs(&s) % 21) / 10.0f;
	p->angle_deg = (float)((int)(xs(&s) % 51) - 25);
	/* half extent of the rotated card */
	float a = fabsf(p->angle_deg) * 3.14159265f / 180.0f;
	float half = (21 / 2.0f + 6.0f) * p->module_px * (cosf(a) + sinf(a));
	int fx = w - 2 * (int)half, fy = h - 2 * (int)half;

	p->cx = half + (float)(fx > 1 ? xs(&s) % (unsigned)fx : 0);
	p->cy = half + (float)(fy > 1 ? xs(&s) % (unsigned)fy : 0);
	p->paper = 170 + (int)(xs(&s) % 80);
	p->ink = 10 + (int)(xs(&s) % 60);
	p->bg_lo = 30 + (int)(xs(&s) % 80);
	p->bg_hi = p->bg_lo + 40 + (int)(xs(&s) % 100);
	p->blur = (int)(xs(&s) % 2);	/* 0 or a 3-pixel box (soft focus) */
	p->noise = (int)(xs(&s) % 13);
	p->seed = xs(&s);
}
