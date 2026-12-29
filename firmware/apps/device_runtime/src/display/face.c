/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <lvgl.h>
#include "face.h"
#include "anim.h"

const char *const characters[] = {"MIT", "MAM"};
const char *const moods[] = {
	"idle", "happy", "sad", "excited", "surprise", "thinking", "listen", "speaking",
	"sleeping", "confused", "love", "laughing", "cheer", "party", "connect", "offline"
};

static uint16_t le16(const uint8_t *p)
{
	return p[0] | ((uint16_t)p[1] << 8);
}

/* Validate all runs before publishing pointers to the immutable PSRAM cache. */
int clip_open(struct clip *clip, const uint8_t *data, size_t size)
{
	struct clip parsed;

	for (int i = 0; i < FRAMES; i++) {
		parsed.frame[i] = data;
		unsigned left = WIDTH * HEIGHT;

		while (left) {
			if (size < 4 || !le16(data) || le16(data) > left) {
				return -EINVAL;
			}
			left -= le16(data);
			size -= 4;
			data += 4;
		}
	}
	if (size) {
		return -EINVAL;
	}
	*clip = parsed;
	return 0;
}

void clip_decode(const struct clip *clip, unsigned frame, uint16_t *dst)
{
	const uint8_t *p = clip->frame[frame];
	uint16_t *end = dst + WIDTH * HEIGHT;

	while (dst < end) {
		uint16_t count = le16(p);
		uint16_t color = le16(p + 2);

		while (count--) {
			*dst++ = color;
		}
		p += 4;
	}
}

/*
 * Decode a frame over the previous one and mark each TILE x TILE square that
 * changed. Between two frames of a clip only the eyes, mouth and small effects
 * change (about 10 % of the screen in 16 px tiles), so the SPI panel redraws
 * those squares instead of the whole 480x320 picture.
 */
static lv_image_dsc_t image = {
	.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
		   .w = WIDTH, .h = HEIGHT, .stride = WIDTH * 2},
	.data_size = WIDTH * HEIGHT * 2
};
static uint16_t *buffer, *from_px, *to_px;
static lv_obj_t *picture, *caption, *who;
static const struct clip *active;
static struct anim anim;
static unsigned last_frame, to_frame, last_mix;

static uint8_t dirty[TILES_Y][TILES_X];
static int mouth = -1;	/* lip-sync level asked for, or -1 */
static int mouth_drawn = -1;	/* the level pasted into the picture, or -1 */

static inline bool in_mouth(unsigned x, unsigned y)
{
	return mouth >= 0 && x - MOUTH_X < MOUTH_W && y - MOUTH_Y < MOUTH_H;
}

static void clip_decode_dirty(const struct clip *clip, unsigned frame, uint16_t *dst)
{
	const uint8_t *p = clip->frame[frame];
	unsigned i = 0, x = 0, y = 0;

	memset(dirty, 0, sizeof(dirty));
	while (i < WIDTH * HEIGHT) {
		uint16_t count = le16(p);
		uint16_t color = le16(p + 2);

		for (; count; count--, i++) {
			if (dst[i] != color && !in_mouth(x, y)) {
				dst[i] = color;
				dirty[y / TILE][x / TILE] = 1;
			}
			if (++x == WIDTH) {
				x = 0;
				y++;
			}
		}
		p += 4;
	}
}

/* Mouth pictures (assets.py mouth(): RLE like the clips, MOUTH_W x MOUTH_H). */
static const uint8_t mouth_data[] = {
#include "mouth.inc"
};
static const uint8_t *mouth_pic[FACE_MOUTHS];

static void mouths_open(void)
{
	const uint8_t *p = mouth_data;
	size_t size = sizeof(mouth_data);

	for (int i = 0; i < FACE_MOUTHS; i++) {
		const uint8_t *start = p;
		unsigned left = MOUTH_W * MOUTH_H;

		while (left) {
			if (size < 4 || !le16(p) || le16(p) > left) {
				printf("mouth pictures broken: no lip-sync\n");
				memset(mouth_pic, 0, sizeof(mouth_pic));
				return;
			}
			left -= le16(p);
			size -= 4;
			p += 4;
		}
		mouth_pic[i] = start;
	}
}

/* Paste a mouth picture into the box, marking what changed (dirty is not
 * cleared: the caller does that).
 */
static void mouth_paste(int level)
{
	const uint8_t *p = mouth_pic[level];
	uint16_t *row = buffer + MOUTH_Y * WIDTH + MOUTH_X;
	unsigned x = 0, y = 0;

	while (y < MOUTH_H) {
		uint16_t count = le16(p);
		uint16_t color = le16(p + 2);

		for (; count; count--) {
			if (row[x] != color) {
				row[x] = color;
				dirty[(MOUTH_Y + y) / TILE][(MOUTH_X + x) / TILE] = 1;
			}
			if (++x == MOUTH_W) {
				x = 0;
				y++;
				row += WIDTH;
			}
		}
		p += 4;
	}
	mouth_drawn = level;
}

/* A level asked for before the first frame (or with no clip) is pasted with
 * the next frame or fade step.
 */
static void mouth_catch_up(void)
{
	if (mouth >= 0 && mouth_drawn != mouth) {
		mouth_paste(mouth);
	}
}

BUILD_ASSERT(FRAMES == ANIM_FRAMES, "anim.c steps through the 6 frames of a clip");

/* One cross-fade step: buffer = mix of from_px and to_px, marking what changed.
 * Where both pictures agree (the background, most of the face) nothing is
 * mixed, so a step costs about what a frame step does.
 */
static void blend_dirty(unsigned mix)
{
	unsigned i = 0;

	memset(dirty, 0, sizeof(dirty));
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++, i++) {
			uint16_t f = from_px[i], t = to_px[i];
			uint16_t c = f == t ? t : anim_blend565(f, t, mix);

			if (buffer[i] != c && !in_mouth(x, y)) {
				buffer[i] = c;
				dirty[y / TILE][x / TILE] = 1;
			}
		}
	}
}

/*
 * Hand the changed tiles to LVGL as rectangles: runs of tiles in one tile row,
 * stacked with the run right above when both span the same columns. LVGL keeps
 * at most LV_INV_BUF_SIZE (32) areas and redraws the whole screen beyond that.
 * So when there are more than MAX_AREAS rectangles (5 of 80 frames of the
 * sample clips), rectangles that touch are joined until few enough are left.
 */
static bool touching(const lv_area_t *a, const lv_area_t *b)
{
	return a->x1 <= b->x2 + 1 && b->x1 <= a->x2 + 1 &&
	       a->y1 <= b->y2 + 1 && b->y1 <= a->y2 + 1;
}

static int join_touching(lv_area_t *areas, int n)
{
	for (int i = 0; i < n && n > MAX_AREAS; i++) {
		for (int j = i + 1; j < n && n > MAX_AREAS; j++) {
			if (touching(&areas[i], &areas[j])) {
				lv_area_t *a = &areas[i], *b = &areas[j];

				a->x1 = LV_MIN(a->x1, b->x1);
				a->y1 = LV_MIN(a->y1, b->y1);
				a->x2 = LV_MAX(a->x2, b->x2);
				a->y2 = LV_MAX(a->y2, b->y2);
				areas[j] = areas[--n];
				j = i; /* the grown rectangle may touch earlier ones */
			}
		}
	}
	return n;
}

static void invalidate_dirty(void)
{
	static lv_area_t areas[RUNS_MAX];
	int n = 0;

	for (int ty = 0; ty < TILES_Y; ty++) {
		for (int tx = 0; tx < TILES_X; tx++) {
			if (!dirty[ty][tx]) {
				continue;
			}
			int x0 = tx;

			while (tx < TILES_X && dirty[ty][tx]) {
				tx++;
			}
			lv_area_t run = {
				.x1 = x0 * TILE, .y1 = ty * TILE,
				.x2 = tx * TILE - 1, .y2 = ty * TILE + TILE - 1
			};
			int k;

			for (k = 0; k < n; k++) {
				if (areas[k].x1 == run.x1 && areas[k].x2 == run.x2 &&
				    areas[k].y2 + 1 == run.y1) {
					areas[k].y2 = run.y2;
					break;
				}
			}
			if (k < n) {
				continue;
			}
			if (n == RUNS_MAX) { /* most of the screen changed */
				lv_obj_invalidate(picture);
				return;
			}
			areas[n++] = run;
		}
	}
	n = join_touching(areas, n);
	if (n > MAX_AREAS) {
		lv_obj_invalidate(picture);
		return;
	}
	/* LVGL takes screen coordinates: the picture is centred, so on a panel
	 * lower than 320 rows (QSPI 480x272) it starts above the screen
	 */
	lv_area_t at;

	lv_obj_get_coords(picture, &at);
	for (int k = 0; k < n; k++) {
		lv_area_move(&areas[k], at.x1, at.y1);
		lv_obj_invalidate_area(picture, &areas[k]);
	}
}

static void clicked(lv_event_t *event)
{
	(void)event;
	face_next();
}

static void clicked_who(lv_event_t *event)
{
	(void)event;
	face_switch_character();
}

static lv_obj_t *bottom_button(int width, lv_align_t align, int x, lv_event_cb_t cb,
			       lv_obj_t **label)
{
	lv_obj_t *button = lv_button_create(lv_screen_active());

	lv_obj_set_size(button, width, 39);
	lv_obj_align(button, align, x, -4);
	lv_obj_set_style_bg_color(button, lv_color_hex(0x162445), 0);
	lv_obj_set_style_bg_opa(button, LV_OPA_90, 0);
	lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
	*label = lv_label_create(button);
	lv_obj_set_style_text_color(*label, lv_color_white(), 0);
	lv_obj_center(*label);
	return button;
}

void face_init(uint16_t *pixels, uint16_t *from, uint16_t *to)
{
	buffer = pixels;
	from_px = from;
	to_px = to;
	anim_init(&anim);
	mouths_open();
	image.data = (uint8_t *)pixels;
	picture = lv_image_create(lv_screen_active());
	lv_image_set_src(picture, &image);
	lv_obj_center(picture);
	/* left: the character (touch to switch), right of it: Next */
	bottom_button(96, LV_ALIGN_BOTTOM_LEFT, 8, clicked_who, &who);
	bottom_button(250, LV_ALIGN_BOTTOM_MID, 40, clicked, &caption);
	memset(buffer, 0, WIDTH * HEIGHT * 2);
	lv_obj_invalidate(picture); /* first frame: whole screen */
	lv_label_set_text(who, "MIT");
	lv_label_set_text(caption, "Next >");
}

void face_tick(uint32_t now)
{
	/* Skip late frames and fade steps rather than building a backlog on a
	 * slow SPI panel: anim_at() says what should be on screen now.
	 */
	struct anim_pos p = anim_at(&anim, now);

	if (!active) {
		return;
	}
	if (p.blending) {
		bool fresh = p.frame != to_frame;

		if (fresh) {
			clip_decode(active, p.frame, to_px);
			to_frame = p.frame;
		}
		if (fresh || p.mix != last_mix) {
			blend_dirty(p.mix);
			mouth_catch_up();
			invalidate_dirty();
			last_mix = p.mix;
		}
		last_frame = FRAMES;	/* the clean frame comes after the fade */
		return;
	}
	if (p.frame != last_frame) {
		clip_decode_dirty(active, p.frame, buffer);
		mouth_catch_up();
		invalidate_dirty();
		last_frame = p.frame;
	}
}

void face_play(const struct clip *clip, int id, unsigned intensity, unsigned transition_ms,
	       uint32_t now)
{
	char text[48];

	if (id == anim.clip && clip == active) {
		anim_play(&anim, id, intensity, 0, now);	/* speed only */
		return;
	}
	if (transition_ms && anim.clip >= 0) {
		/* fade from what is on screen, even half way through a fade */
		memcpy(from_px, buffer, WIDTH * HEIGHT * 2);
	}
	anim_play(&anim, id, intensity, transition_ms, now);
	active = clip;
	last_frame = to_frame = FRAMES;
	last_mix = ANIM_MIX_FULL + 1;
	snprintf(text, sizeof(text), "%s     Next >", moods[id % MOODS]);
	lv_label_set_text(caption, text);
	lv_label_set_text(who, characters[id / MOODS]);
	face_tick(now);
}

unsigned face_period_ms(void)
{
	return anim.period_ms;
}

void face_mouth(int level)
{
	if (level >= FACE_MOUTHS || (level >= 0 && !mouth_pic[level])) {
		level = -1;
	}
	if (level == mouth) {
		return;
	}
	mouth = level;
	if (!active) {
		return;
	}
	if (level < 0) {
		/* the clip's own mouth again: the next tick redraws the frame or
		 * the fade step, and only the box differs
		 */
		last_frame = FRAMES;
		last_mix = ANIM_MIX_FULL + 1;
		mouth_drawn = -1;
		return;
	}
	memset(dirty, 0, sizeof(dirty));
	mouth_paste(level);
	invalidate_dirty();
}
