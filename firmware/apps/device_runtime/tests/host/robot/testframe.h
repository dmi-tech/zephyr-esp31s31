/*
 * Synthetic camera frames: a QR card (src/testcards.h) drawn into a grey
 * image with rotation, uneven light, low contrast, blur and noise. The
 * "vision" test runs them through vision.c on the board, before the OV2640
 * is wired, and the PC harness checks the same frames.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_TESTFRAME_H
#define DMIS31_ROBOT_TESTFRAME_H

#include <stdint.h>

struct testframe_params {
	int card;		/* index into TESTCARDS, -1 = no card */
	float module_px;	/* QR module size on the frame */
	float cx, cy;		/* card centre */
	float angle_deg;
	int paper, ink;		/* grey levels of the card */
	int bg_lo, bg_hi;	/* background gradient */
	int blur;		/* box blur radius in pixels, 0 = none */
	int noise;		/* +- uniform noise amplitude */
	uint32_t seed;
};

/* Fills img (w x h). Returns the payload of the card drawn, or "" for none. */
const char *testframe_draw(uint8_t *img, int w, int h, const struct testframe_params *p);

/* The k-th frame of the standard test set (k = 0..n-1): cards cycle through
 * TESTCARDS, size, angle, light and noise vary with a fixed seed.
 */
void testframe_params_k(struct testframe_params *p, int k, int w, int h);

#endif
