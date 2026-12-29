/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "vision.h"
#include <stddef.h>

enum { CARD_W = 160, CARD_H = 120, CARD_BYTES = CARD_W * CARD_H };
struct camera_reader {
    struct vision decoder;
    struct vision_track tracker;
    uint32_t pos;
    uint8_t crc[4];
};
int camera_reader_init(struct camera_reader *r, int (*find)(const char *));
bool camera_feed(struct camera_reader *r, uint8_t byte, uint32_t now, struct vision_card *out);
void camera_close(struct camera_reader *r);
int camera_scan(int (*find)(const char *), bool (*cancel)(void), struct vision_card *card);
