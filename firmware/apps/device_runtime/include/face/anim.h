/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Animation Engine: how the face shows the Emotion Manager's choice
 * (emotion.h) with the 6-frame clips of samples/dmis31_display.
 *
 * - intensity sets the clip speed: ANIM_PERIOD_MS per frame at EMO_INTENSITY
 *   (70, the speed the clips were made for), faster when stronger:
 *   period = 330 * 170 / (100 + intensity), 561 ms at 0 .. 280 ms at 100.
 *   A new intensity for the same clip keeps the frame being shown.
 * - transition_ms cross-fades from the picture on screen to the new clip in
 *   steps of ANIM_BLEND_STEP_MS (each step is one partial redraw: a full one
 *   takes ~210 ms on the SPI panel, a step of changed tiles ~60 ms); 0 cuts.
 *   The new clip runs from the start of the fade.
 *
 * Portable (no Zephyr headers): times are milliseconds from the caller, and
 * the pixels are RGB565 (the clip format, samples/dmis31_display/assets.py).
 */
#ifndef DMIS31_ANIM_H
#define DMIS31_ANIM_H

#include <stdbool.h>
#include <stdint.h>

#define ANIM_FRAMES 6
#define ANIM_INTENSITY 70	/* = EMO_INTENSITY: the speed the clips were made for */
#define ANIM_PERIOD_MS 330	/* frame time at ANIM_INTENSITY */
#define ANIM_BLEND_STEP_MS 80	/* one cross-fade step */
#define ANIM_MIX_FULL 32	/* mix weight of the new picture alone */

struct anim {
	int clip;		/* -1: none */
	uint8_t intensity;
	uint16_t period_ms;
	uint32_t start_ms;	/* when frame 0 of the clip began */
	uint32_t blend_start_ms;
	uint16_t blend_ms;	/* 0: no fade */
};

struct anim_pos {
	int clip;
	unsigned frame;		/* 0..ANIM_FRAMES-1 */
	unsigned mix;		/* weight of the new clip, 0..ANIM_MIX_FULL */
	bool blending;		/* mix < ANIM_MIX_FULL */
};

unsigned anim_period_ms(unsigned intensity);
void anim_init(struct anim *a);
/* Show clip at intensity, fading in over transition_ms when the clip changes. */
void anim_play(struct anim *a, int clip, unsigned intensity, unsigned transition_ms,
	       uint32_t now_ms);
struct anim_pos anim_at(const struct anim *a, uint32_t now_ms);

/* from and to mixed: w = 0 gives from, ANIM_MIX_FULL gives to. */
uint16_t anim_blend565(uint16_t from, uint16_t to, unsigned w);

#endif
