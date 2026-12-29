/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { WIDTH = 480, HEIGHT = 320, FRAMES = 6, MOODS = 16, CHARACTERS = 2 };
/* Partial redraw: squares of TILE pixels, at most MAX_AREAS rectangles a frame
 * (LVGL's limit is 32: room is left for the button label), RUNS_MAX runs before
 * joining.
 */
enum { TILE = 16, TILES_X = WIDTH / TILE, TILES_Y = HEIGHT / TILE, MAX_AREAS = 24,
       RUNS_MAX = 64 };
/* Lip-sync: the mouth box of every face (assets.py MOUTH_BOX). It holds the
 * mouth of all moods and nothing else, so a mouth picture pasted there hides
 * the clip's own mouth. FACE_MOUTHS levels, 0 closed .. 3 wide (audio_mgr.h).
 */
enum { MOUTH_X = 188, MOUTH_Y = 172, MOUTH_W = 104, MOUTH_H = 88, FACE_MOUTHS = 4 };
extern const char *const moods[MOODS];
extern const char *const characters[CHARACTERS];

struct clip {
	const uint8_t *frame[FRAMES];
};

int clip_open(struct clip *clip, const uint8_t *data, size_t size);
void clip_decode(const struct clip *clip, unsigned frame, uint16_t *dst);
/* pixels: the picture LVGL shows; from, to: scratch pictures of a cross-fade */
void face_init(uint16_t *pixels, uint16_t *from, uint16_t *to);
/* Clip id (character * MOODS + mood) at intensity (clip speed, anim.h),
 * cross-fading from the picture on screen over transition_ms (0: cut).
 * The same id again only changes the speed.
 */
void face_play(const struct clip *clip, int id, unsigned intensity, unsigned transition_ms,
	       uint32_t now);
unsigned face_period_ms(void);
/* Lip-sync: mouth level 0..FACE_MOUTHS-1 over the clip, or -1 for the clip's
 * own mouth. Redraws only the mouth box, at once; clip frames and fades leave
 * the box alone while a level is shown.
 */
void face_mouth(int level);
void face_tick(uint32_t now);
/* Touch buttons at the bottom of the screen, implemented by the application:
 * "Next >" and the character name (MIT/MAM: switch character).
 */
void face_next(void);
void face_switch_character(void);
