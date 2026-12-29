/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Display Service API: what the application (main.c: demo, Next button, shell,
 * talk turns) asks of the screen, without LVGL, clips or the panel:
 *
 *   Application -> Display Service API -> Animation Player (face.c, anim.c)
 *               -> LVGL -> Display Backend (disp_backend.h)
 *
 * The service owns the clip cache (MIT clips from the SD card, the idle clip
 * in flash until they are loaded), the picture buffers in PSRAM and the
 * backend. Call it from one thread only: the one that runs LVGL.
 */
#ifndef DMIS31_DISPLAY_SERVICE_H
#define DMIS31_DISPLAY_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

/* Faces: a mood (face.h moods[]) of the character chosen with
 * disp_set_character(). Mầm & Mít (SWE2): the device picks the character, the
 * server sends emotion names only. Clip id = character * MOODS + mood.
 */
#define DISP_MOODS 16
#define DISP_CHARACTERS 2	/* 0 MIT, 1 MAM (face.h characters[]) */

/* Backend probe, buffers, first frame (MIT idle), panel and backlight on.
 * 0 or -errno (message printed).
 */
int disp_init(void);
/* Shows mood (of the current character) at intensity (clip speed) with a
 * cross-fade of transition_ms (0: cut), as anim.h describes. The same mood
 * again only changes the speed.
 */
void disp_show(int mood, unsigned intensity, unsigned transition_ms);
/* The mood asked for last, or -1. */
int disp_face(void);
/* Switches to character c: the mood on screen is shown again in the other
 * character (a cut, same intensity). Not kept across a restart (MIT).
 */
void disp_set_character(int c);
int disp_character(void);
const char *disp_character_name(void);
/* Frame period of the face being shown, ms. */
unsigned disp_period_ms(void);
/* Lip-sync: mouth level 0..3 over the face (face.h FACE_MOUTHS), or -1 for
 * the clip's own mouth. A new level is drawn at once, before any clip frame
 * or fade step that is due (those wait for the next disp_tick()), and the call
 * returns when the mouth box is on the panel (~20 ms on SPI).
 */
void disp_mouth(int level);
/* Draws what is due now (frame steps, fade steps, LVGL). */
void disp_tick(void);
/* Waits until LVGL has sent its last area to the panel (as LVGL itself waits
 * before its next refresh): the picture is then on the glass. For measuring.
 */
void disp_wait_flushed(void);
void disp_backlight(int percent);
/* Times a full redraw, clip frame steps and a 400 ms fade (prints them). */
void disp_bench(void);
/* Backend name and size, e.g. "SPI ST7796S 480x320". */
const char *disp_describe(void);

#endif
