/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <zephyr/kernel.h>
#include <nsi_main.h>

#define REQUIRE(expr) do { \
    if (!(expr)) { \
        printk("FAIL %s:%d %s at %lld ms\n", __FILE__, __LINE__, #expr, k_uptime_get()); \
        nsi_exit(1); \
    } \
} while (0)

void panel_boot(void);
void panel_snapshot(const char *name);
void panel_caption(const char *expected);
bool panel_has_text(void);
unsigned panel_updates(void);
void panel_light(void);
#ifdef CONFIG_ST7796S
void panel_window(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                  const uint8_t *bytes, size_t size);
#define PANEL_COUNT "windows"
#else
#define PANEL_COUNT "frames"
#endif
unsigned panel_mouth_ink(void);
