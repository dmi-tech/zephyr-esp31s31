/*
 * Panel back end of the robot screens: takes rectangles of RGB565 pixels from
 * gfx_render(). Two implementations, chosen by the devicetree:
 *
 *   lcd_zephyr.c   the board's 0.96" ST7735S (160x80) through the Zephyr
 *                  display API, as long as the 4.3" panel is not wired
 *   lcd_nv3041a.c  the 4.3" NV3041A (480x272) on QSPI (lcd43.overlay)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_LCD_H
#define DMIS31_ROBOT_LCD_H

#include <stdbool.h>
#include <stdint.h>

/* Returns 0 when the panel is ready. */
int lcd_init(void);
bool lcd_ready(void);
int lcd_width(void);
int lcd_height(void);
/* true: pixels must be stored high byte first (gfx_target.swap) */
bool lcd_swap(void);
const char *lcd_name(void);
/* Writes a w x h block at x, y. */
void lcd_flush(void *ctx, int x, int y, int w, int h, const uint16_t *px);
/* Backlight 0..100 %. */
void lcd_backlight(int percent);

#endif
