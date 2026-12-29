/*
 * Small band renderer for the robot screens (plan 2.4, R-L03/R-L04).
 *
 * A screen is a display list (struct gfx_scene). gfx_render() draws any
 * rectangle of it, a band of rows at a time, into a small buffer and hands
 * each band to a flush callback. No frame buffer is needed: the panel keeps
 * the picture in its GRAM, and a moving word highlight redraws only the two
 * word boxes. Plain C, no Zephyr: the PC harness renders the same scenes to
 * image files.
 *
 * Pixels are RGB565 in CPU order; the target sets swap = true when the panel
 * wants the high byte first.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_GFX_H
#define DMIS31_ROBOT_GFX_H

#include <stdbool.h>
#include <stdint.h>

typedef uint16_t gfx_color;

#define GFX_RGB(r, g, b)                                                                           \
	((gfx_color)((((r) & 0xf8) << 8) | (((g) & 0xfc) << 3) | (((b) & 0xff) >> 3)))

struct gfx_glyph {
	uint32_t off;	/* into gfx_font.bits */
	uint8_t w, h;
	int8_t x0, y0;	/* bitmap position from pen x / top of the ascent line */
	uint8_t adv;
};

struct gfx_font {
	const uint8_t *bits;
	const struct gfx_glyph *glyphs;
	uint8_t first, last;
	uint8_t ascent, descent, height;
};

struct gfx_rect {
	int16_t x, y, w, h;
};

enum gfx_kind {
	GFX_FILL,	/* rectangle, optional corner radius */
	GFX_TEXT,	/* one line of text, top-left at r.x/r.y; r.w/r.h = its box */
	GFX_IMAGE,	/* RGB565 picture, r.w x r.h, rows of r.w pixels */
	GFX_STAR,	/* five-point star filling the box */
	GFX_BITS,	/* 1-bit mask (rows padded to a byte), each bit scaled to
			 * scale x scale pixels, set bits in color: QR codes, icons */
};

struct gfx_op {
	uint8_t kind;
	uint8_t radius;	/* GFX_FILL corners; GFX_BITS scale */
	gfx_color color;
	struct gfx_rect r;
	const struct gfx_font *font;
	const char *text;	/* not copied: must live until rendered */
	uint16_t len;
	uint16_t bits_w;	/* GFX_BITS: mask width in bits */
	const void *data;	/* GFX_IMAGE pixels / GFX_BITS mask */
};

#define GFX_MAX_OPS 112

struct gfx_scene {
	int16_t w, h;
	gfx_color bg;
	uint16_t n;
	bool overflow;	/* an op did not fit */
	struct gfx_op op[GFX_MAX_OPS];
};

struct gfx_target {
	int16_t w, h;
	uint16_t *band;		/* band_px pixels */
	uint32_t band_px;	/* at least w (one full row) */
	bool swap;		/* store RGB565 high byte first */
	void (*flush)(void *ctx, int x, int y, int w, int h, const uint16_t *px);
	void *ctx;
};

void gfx_scene_init(struct gfx_scene *s, int w, int h, gfx_color bg);
struct gfx_op *gfx_fill(struct gfx_scene *s, int x, int y, int w, int h, int radius,
			gfx_color c);
/* Text of len bytes (len < 0: up to the NUL). Returns the op, whose r.w/r.h
 * give the drawn size.
 */
struct gfx_op *gfx_text(struct gfx_scene *s, const struct gfx_font *f, int x, int y,
			const char *text, int len, gfx_color c);
struct gfx_op *gfx_image(struct gfx_scene *s, int x, int y, int w, int h, const uint16_t *px);
struct gfx_op *gfx_star(struct gfx_scene *s, int x, int y, int size, gfx_color c);
struct gfx_op *gfx_bits(struct gfx_scene *s, int x, int y, const uint8_t *mask, int bits_w,
			int bits_h, int scale, gfx_color c);

int gfx_text_width(const struct gfx_font *f, const char *text, int len);

struct gfx_rect gfx_union(struct gfx_rect a, struct gfx_rect b);
struct gfx_rect gfx_intersect(struct gfx_rect a, struct gfx_rect b);
static inline bool gfx_empty(struct gfx_rect r)
{
	return r.w <= 0 || r.h <= 0;
}

/* Draws area (clipped to the scene) band by band. Returns the number of
 * pixels flushed.
 */
uint32_t gfx_render(const struct gfx_target *t, const struct gfx_scene *s, struct gfx_rect area);

#endif
