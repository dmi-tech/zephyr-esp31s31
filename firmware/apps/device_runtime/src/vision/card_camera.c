/* SPDX-License-Identifier: Apache-2.0 */
#include "card_camera.h"
#include "progress.h"
#include <string.h>

int camera_reader_init(struct camera_reader *r, int (*find)(const char *))
{
    memset(r, 0, sizeof *r);
    vision_track_init(&r->tracker);
    return vision_init(&r->decoder, CARD_W, CARD_H, find);
}

void camera_close(struct camera_reader *r)
{
    if (r->decoder.gray) memset(r->decoder.gray, 0, CARD_BYTES);
    vision_free(&r->decoder);
}

/* DQR1 | CRC32-LE | 160x120 grayscale. Bound all sizes locally. Only one
 * unambiguous known card repeated in two different frames is actionable. */
bool camera_feed(struct camera_reader *r, uint8_t byte, uint32_t now, struct vision_card *out)
{
    if (r->pos < 4) {
        r->pos = byte == "DQR1"[r->pos] ? r->pos + 1 : byte == 'D';
        return false;
    }
    if (r->pos < 8) {
        r->crc[r->pos++ - 4] = byte;
        return false;
    }
    uint8_t *gray = vision_image(&r->decoder);
    gray[r->pos++ - 8] = byte;
    if (r->pos < CARD_BYTES + 8) return false;
    r->pos = 0;
    uint32_t expected = r->crc[0] | (r->crc[1] << 8) | (r->crc[2] << 16) | ((uint32_t)r->crc[3] << 24);
    struct vision_card cards[2];
    bool valid = progress_crc32(gray, CARD_BYTES) == expected &&
                 vision_decode(&r->decoder, cards, 2) == 1 && cards[0].kind != VK_UNKNOWN;
    return vision_track_feed(&r->tracker, valid ? cards : NULL, now, out);
}
