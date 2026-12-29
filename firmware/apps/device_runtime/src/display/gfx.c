/* Band renderer, see gfx.h. SPDX-License-Identifier: Apache-2.0 */
#include <string.h>

#include "gfx.h"

#define MIN_(a, b) ((a) < (b) ? (a) : (b))
#define MAX_(a, b) ((a) > (b) ? (a) : (b))

void gfx_scene_init(struct gfx_scene *s, int w, int h, gfx_color bg)
{
	s->w = (int16_t)w;
	s->h = (int16_t)h;
	s->bg = bg;
	s->n = 0;
	s->overflow = false;
}

static struct gfx_op *new_op(struct gfx_scene *s, enum gfx_kind k, int x, int y, int w, int h,
			     gfx_color c)
{
	if (s->n >= GFX_MAX_OPS) {
		s->overflow = true;
		return NULL;
	}
	struct gfx_op *o = &s->op[s->n++];

	memset(o, 0, sizeof(*o));
	o->kind = (uint8_t)k;
	o->color = c;
	o->r = (struct gfx_rect){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
	return o;
}

struct gfx_op *gfx_fill(struct gfx_scene *s, int x, int y, int w, int h, int radius, gfx_color c)
{
	struct gfx_op *o = new_op(s, GFX_FILL, x, y, w, h, c);

	if (o) {
		o->radius = (uint8_t)MIN_(radius, MIN_(w, h) / 2);
	}
	return o;
}

int gfx_text_width(const struct gfx_font *f, const char *text, int len)
{
	int w = 0;

	if (len < 0) {
		len = (int)strlen(text);
	}
	for (int i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)text[i];

		if (ch < f->first || ch > f->last) {
			ch = '?';
		}
		w += f->glyphs[ch - f->first].adv;
	}
	return w;
}

struct gfx_op *gfx_text(struct gfx_scene *s, const struct gfx_font *f, int x, int y,
			const char *text, int len, gfx_color c)
{
	if (len < 0) {
		len = (int)strlen(text);
	}
	struct gfx_op *o = new_op(s, GFX_TEXT, x, y, gfx_text_width(f, text, len), f->height, c);

	if (o) {
		o->font = f;
		o->text = text;
		o->len = (uint16_t)len;
	}
	return o;
}

struct gfx_op *gfx_image(struct gfx_scene *s, int x, int y, int w, int h, const uint16_t *px)
{
	struct gfx_op *o = new_op(s, GFX_IMAGE, x, y, w, h, 0);

	if (o) {
		o->data = px;
	}
	return o;
}

struct gfx_op *gfx_star(struct gfx_scene *s, int x, int y, int size, gfx_color c)
{
	return new_op(s, GFX_STAR, x, y, size, size, c);
}

struct gfx_op *gfx_bits(struct gfx_scene *s, int x, int y, const uint8_t *mask, int bits_w,
			int bits_h, int scale, gfx_color c)
{
	struct gfx_op *o = new_op(s, GFX_BITS, x, y, bits_w * scale, bits_h * scale, c);

	if (o) {
		o->radius = (uint8_t)scale;
		o->bits_w = (uint16_t)bits_w;
		o->data = mask;
	}
	return o;
}

struct gfx_rect gfx_union(struct gfx_rect a, struct gfx_rect b)
{
	if (gfx_empty(a)) {
		return b;
	}
	if (gfx_empty(b)) {
		return a;
	}
	int x0 = MIN_(a.x, b.x), y0 = MIN_(a.y, b.y);
	int x1 = MAX_(a.x + a.w, b.x + b.w), y1 = MAX_(a.y + a.h, b.y + b.h);

	return (struct gfx_rect){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}

struct gfx_rect gfx_intersect(struct gfx_rect a, struct gfx_rect b)
{
	int x0 = MAX_(a.x, b.x), y0 = MAX_(a.y, b.y);
	int x1 = MIN_(a.x + a.w, b.x + b.w), y1 = MIN_(a.y + a.h, b.y + b.h);

	if (x1 <= x0 || y1 <= y0) {
		return (struct gfx_rect){0, 0, 0, 0};
	}
	return (struct gfx_rect){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}

/* ------------------------------------------------------------- drawing */
struct band {
	uint16_t *px;
	struct gfx_rect clip;	/* screen coordinates of px[0..] */
};

static inline uint16_t *at(const struct band *b, int x, int y)
{
	return &b->px[(y - b->clip.y) * b->clip.w + (x - b->clip.x)];
}

/* a = 0..15 */
static inline gfx_color blend(gfx_color bg, gfx_color fg, unsigned a)
{
	if (a >= 15) {
		return fg;
	}
	if (a == 0) {
		return bg;
	}
	unsigned rb = bg & 0xf81f, g = bg & 0x07e0;
	unsigned frb = fg & 0xf81f, fgg = fg & 0x07e0;

	/* scale to /16 with a+1 so 15 maps close to full */
	a += 1;
	rb = (rb + (((frb - rb) * a) >> 4)) & 0xf81f;
	g = (g + (((fgg - g) * a) >> 4)) & 0x07e0;
	return (gfx_color)(rb | g);
}

static bool in_round(const struct gfx_op *o, int x, int y)
{
	int r = o->radius;

	if (r == 0) {
		return true;
	}
	int cx = -1, cy = -1;

	if (x < o->r.x + r) {
		cx = o->r.x + r;
	} else if (x >= o->r.x + o->r.w - r) {
		cx = o->r.x + o->r.w - r - 1;
	}
	if (y < o->r.y + r) {
		cy = o->r.y + r;
	} else if (y >= o->r.y + o->r.h - r) {
		cy = o->r.y + o->r.h - r - 1;
	}
	if (cx < 0 || cy < 0) {
		return true;
	}
	int dx = x - cx, dy = y - cy;

	return dx * dx + dy * dy <= r * r;
}

static void draw_fill(const struct band *b, const struct gfx_op *o, struct gfx_rect c)
{
	for (int y = c.y; y < c.y + c.h; y++) {
		uint16_t *p = at(b, c.x, y);

		for (int x = c.x; x < c.x + c.w; x++, p++) {
			if (in_round(o, x, y)) {
				*p = o->color;
			}
		}
	}
}

static void draw_text(const struct band *b, const struct gfx_op *o, struct gfx_rect c)
{
	const struct gfx_font *f = o->font;
	int pen = o->r.x;

	for (int i = 0; i < o->len; i++) {
		unsigned char ch = (unsigned char)o->text[i];

		if (ch < f->first || ch > f->last) {
			ch = '?';
		}
		const struct gfx_glyph *g = &f->glyphs[ch - f->first];
		struct gfx_rect gr = {(int16_t)(pen + g->x0), (int16_t)(o->r.y + g->y0), g->w, g->h};
		struct gfx_rect d = gfx_intersect(gr, c);

		pen += g->adv;
		if (gfx_empty(d)) {
			continue;
		}
		int stride = (g->w + 1) / 2;
		const uint8_t *bits = f->bits + g->off;

		for (int y = d.y; y < d.y + d.h; y++) {
			const uint8_t *row = bits + (y - gr.y) * stride;
			uint16_t *p = at(b, d.x, y);

			for (int x = d.x; x < d.x + d.w; x++, p++) {
				int gx = x - gr.x;
				unsigned a = gx & 1 ? row[gx >> 1] & 15 : row[gx >> 1] >> 4;

				*p = blend(*p, o->color, a);
			}
		}
	}
}

static void draw_image(const struct band *b, const struct gfx_op *o, struct gfx_rect c)
{
	const uint16_t *src = o->data;

	for (int y = c.y; y < c.y + c.h; y++) {
		memcpy(at(b, c.x, y), &src[(y - o->r.y) * o->r.w + (c.x - o->r.x)], c.w * 2);
	}
}

static void draw_bits(const struct band *b, const struct gfx_op *o, struct gfx_rect c)
{
	const uint8_t *m = o->data;
	int s = o->radius, stride = (o->bits_w + 7) / 8;

	for (int y = c.y; y < c.y + c.h; y++) {
		const uint8_t *row = m + ((y - o->r.y) / s) * stride;
		uint16_t *p = at(b, c.x, y);

		for (int x = c.x; x < c.x + c.w; x++, p++) {
			int bx = (x - o->r.x) / s;

			if (row[bx >> 3] & (0x80 >> (bx & 7))) {
				*p = o->color;
			}
		}
	}
}

/* Star: 10 vertices on radii 100 and 38 (units), first point up. Each pixel
 * is tested at 4x4 sample points against the outline (even-odd rule), which
 * gives smooth edges.
 */
static const int8_t star_unit[10][2] = {
	{0, -100}, {22, -31}, {95, -31}, {36, 12}, {59, 81},
	{0, 38},   {-59, 81}, {-36, 12}, {-95, -31}, {-22, -31},
};

static bool in_star(float px, float py)
{
	bool in = false;

	for (int i = 0, j = 9; i < 10; j = i++) {
		float xi = star_unit[i][0], yi = star_unit[i][1];
		float xj = star_unit[j][0], yj = star_unit[j][1];

		if ((yi > py) != (yj > py) && px < xi + (xj - xi) * (py - yi) / (yj - yi)) {
			in = !in;
		}
	}
	return in;
}

static void draw_star(const struct band *b, const struct gfx_op *o, struct gfx_rect c)
{
	/* the outline spans x -95..95, y -100..81: fit 190 units in the box */
	float k = 190.0f / (float)o->r.w;	/* units per pixel */
	float cx = o->r.x + o->r.w * 0.5f;
	float cy = o->r.y + (o->r.h - 181.0f / k) * 0.5f + 100.0f / k;

	for (int y = c.y; y < c.y + c.h; y++) {
		uint16_t *p = at(b, c.x, y);

		for (int x = c.x; x < c.x + c.w; x++, p++) {
			unsigned hits = 0;

			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					hits += in_star((x + (sx + 0.5f) / 4 - cx) * k,
							(y + (sy + 0.5f) / 4 - cy) * k);
				}
			}
			if (hits) {
				*p = blend(*p, o->color, hits == 16 ? 15 : hits - 1);
			}
		}
	}
}

uint32_t gfx_render(const struct gfx_target *t, const struct gfx_scene *s, struct gfx_rect area)
{
	struct gfx_rect scr = {0, 0, s->w, s->h};
	uint32_t total = 0;

	area = gfx_intersect(area, scr);
	area = gfx_intersect(area, (struct gfx_rect){0, 0, t->w, t->h});
	if (gfx_empty(area)) {
		return 0;
	}
	int rows = (int)(t->band_px / (uint32_t)area.w);

	if (rows < 1) {
		return 0;
	}
	for (int y0 = area.y; y0 < area.y + area.h; y0 += rows) {
		struct band b = {t->band,
				 {area.x, (int16_t)y0, area.w,
				  (int16_t)MIN_(rows, area.y + area.h - y0)}};
		uint32_t n = (uint32_t)b.clip.w * b.clip.h;

		for (uint32_t i = 0; i < n; i++) {
			b.px[i] = s->bg;
		}
		for (int i = 0; i < s->n; i++) {
			const struct gfx_op *o = &s->op[i];
			struct gfx_rect c = gfx_intersect(o->r, b.clip);

			if (gfx_empty(c) && o->kind != GFX_TEXT) {
				continue;
			}
			switch (o->kind) {
			case GFX_FILL:
				draw_fill(&b, o, c);
				break;
			case GFX_TEXT:
				/* glyph boxes may stick out of the line box (x0 < 0) */
				draw_text(&b, o, b.clip);
				break;
			case GFX_IMAGE:
				draw_image(&b, o, c);
				break;
			case GFX_STAR:
				draw_star(&b, o, c);
				break;
			case GFX_BITS:
				draw_bits(&b, o, c);
				break;
			default:
				break;
			}
		}
		if (t->swap) {
			for (uint32_t i = 0; i < n; i++) {
				b.px[i] = (uint16_t)((b.px[i] >> 8) | (b.px[i] << 8));
			}
		}
		t->flush(t->ctx, b.clip.x, b.clip.y, b.clip.w, b.clip.h, b.px);
		total += n;
	}
	return total;
}
