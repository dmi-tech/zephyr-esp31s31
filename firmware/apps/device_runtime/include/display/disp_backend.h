/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Display Backend: the panel under LVGL (Architecture.xlsx, Future 9:
 * Application -> Display Service API -> Animation Player -> LVGL -> Display
 * Backend -> SPI Backend (ST7796S) | QSPI Backend (future panel)).
 *
 * LVGL draws into the Zephyr display device chosen as zephyr,display; the
 * backend is that device plus what LVGL does not do: checking that it is the
 * panel the clips were made for, turning it on, and the backlight. One backend
 * is built, picked by the devicetree:
 *
 *   disp_backend_spi.c   sitronix,st7796s on mipi-dbi SPI (MSP4031 3.97" 480x320)
 *   disp_backend_qspi.c  dmi,nv3041a on QSPI (4.3" 480x272, qspi43.overlay),
 *                        through the Zephyr display driver display_nv3041a.c;
 *                        builds, not run yet (no panel)
 *
 * A panel with another controller needs its own backend; a build with none
 * fails to link (disp_backend() missing).
 */
#ifndef DMIS31_DISP_BACKEND_H
#define DMIS31_DISP_BACKEND_H

#include <stdint.h>

struct disp_backend {
	const char *name;		/* e.g. "SPI ST7796S" */
	uint16_t width, height;
	/* Checks the panel (ready, size, RGB565). 0 or -errno. */
	int (*probe)(void);
	/* Shows the panel (blanking off) and sets the backlight. 0 or -errno. */
	int (*on)(int backlight_percent);
	int (*backlight)(int percent);
};

/* The backend of this build. */
const struct disp_backend *disp_backend(void);

#endif
