/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "card_camera.h"
#include "field_bus.h"
#include "lesson_store.h"
#include "testframe.h"

static const char *words[] = {"dog", "cat"};
static const char *word(int i) { return words[i]; }
static int find(const char *s) { return !strcmp(s, "cat") ? 1 : !strcmp(s, "dog") ? 0 : -1; }
static const char *names[] = {"DMIWORDS.BIN", "DMIWORDS.TMP", "DMIWORDS.BAK",
                              "PROGRESS.BIN", "PROGRESS.TMP", "PROGRESS.BAK"};
static struct record {
    uint8_t bytes[PROGRESS_MAX_BYTES + 1];
    int n;
} files[6];
static bool fail;
static int writes;

static int get(const char *s, uint32_t off, void *dst, size_t n)
{
    assert(!off);
    for (int i = 0; i < 6; ++i) {
        if (strcmp(names[i], s)) continue;
        int len = files[i].n;
        if (len <= 0) return len;
        assert(len <= (int)n);
        memcpy(dst, files[i].bytes, len);
        return len;
    }
    assert(0);
    return -EINVAL;
}

static int put(const char *s, const void *src, size_t n)
{
    assert(!strcmp(s, names[0]));
    if (fail) return -EIO;
    ++writes;
    memcpy(files[0].bytes, src, n);
    files[0].n = n;
    return 0;
}

static void migration(void)
{
    struct lesson_store store;
    struct lesson b;
    lesson_init(&b, 2, 11);
    for (int i = 0; i < 6; i++) files[i].n = -ENOENT;
    assert(!lesson_restore(&store, &b, find, get, put) && !writes);
    b.seen[1] = 5;
    b.correct[1] = 2;
    b.stars = 8;
    uint32_t version = 31;
    files[3].n = progress_save(&b, word, &version, files[3].bytes, PROGRESS_MAX_BYTES);
    struct record old = files[3];
    fail = true;
    assert(lesson_restore(&store, &b, find, get, put) == -EIO && !store.writable && !writes);
    fail = false;
    lesson_init(&b, 2, 12);
    assert(!lesson_restore(&store, &b, find, get, put) && writes == 1);
    assert(!memcmp(files[0].bytes, old.bytes, old.n) && b.correct[1] == 2 && b.seen[1] == 5);
    assert(store.saves == 32 && b.stars == 8);
    b.stars = 9;
    assert(!lesson_commit(&store, &b, word, put) && writes == 2);
    assert(!lesson_restore(&store, &b, find, get, put) && b.stars == 9 && store.saves == 33);
    fail = true;
    assert(lesson_commit(&store, &b, word, put) == -EIO && store.saves == 33);
    assert(!memcmp(&old, files + 3, sizeof old));
    fail = false;
    for (int n = 0; n <= old.n; ++n) {
        files[0] = old;
        files[0].n = n;
        files[0].bytes[7] ^= 1;
        assert(lesson_restore(&store, &b, find, get, put) == -EBADMSG);
        assert(lesson_commit(&store, &b, word, put) == -EROFS);
    }
    files[0].n = PROGRESS_MAX_BYTES + 1;
    assert(lesson_restore(&store, &b, find, get, put) == -EBADMSG);
    files[0].n = -EIO;
    assert(lesson_restore(&store, &b, find, get, put) == -EIO);
    files[0].n = -ENOENT;
    for (int i = 1; i < 3; ++i) {
        files[i] = old;
        assert(lesson_restore(&store, &b, find, get, put) == -EROFS && !store.writable);
        files[i].n = -ENOENT;
    }
    files[3].bytes[old.n - 1] ^= 1;
    assert(lesson_restore(&store, &b, find, get, put) == -EBADMSG);
    files[5] = old;
    assert(!lesson_restore(&store, &b, find, get, put) && writes == 3);
    puts("OK offline progress, power cuts, read and write failure, backup precedence");
}

static void camera(void)
{
    struct camera_reader reader;
    assert(camera_reader_init(&reader, find) == 0);
    struct testframe_params p = {.card=0, .module_px=3, .cx=80, .cy=60, .paper=235,
        .ink=12, .bg_lo=112, .bg_hi=200, .noise=5, .seed=7, .angle_deg=6};
    uint8_t frame[8 + CARD_BYTES] = "DQR1";
    assert(!strcmp(testframe_draw(frame+8, CARD_W, CARD_H, &p), "W:cat"));
    uint32_t crc = progress_crc32(frame+8, CARD_BYTES);
    for (unsigned i = 0; i < 4; ++i) frame[4+i] = crc >> (8*i);
    struct vision_card card;
    for (unsigned i = 0; i < 4; ++i) {
        bool seen = false;
        if (i == 0 || i == 1) frame[4] ^= 1;
        for (unsigned j = 0; j < sizeof frame; ++j)
            seen |= camera_feed(&reader, frame[j], i * 250, &card);
        assert(seen == (i == 2));
        if (seen) assert(card.kind == VK_WORD && card.index == 1);
    }
    camera_close(&reader);
    vision_parse("M:repeat", -1, find, &card);
    assert(card.kind == VK_MODE && card.index == LM_REPEAT);
    vision_parse("W:cat\0X", 7, find, &card);
    assert(card.kind == VK_UNKNOWN);
    puts("OK noisy rotated QR, CRC failure, two-frame stability, duplicate suppression");
}

int main(void)
{
    migration();
    camera();
    uint16_t size;
    assert(monitor_frame(1, 1, true, 15) && !monitor_frame(1, 1, false, 15));
    assert(!monitor_frame(1, 2, true, 8) && !monitor_frame(1, 1, true, 16));
    assert(!monitor_register(0, &size, 65537, 64) && size == 1);
    assert(!monitor_register(1, &size, 2, 64) && size == 64);
    assert(monitor_register(2, &size, 0, 0) < 0);
    puts("OK CAN FD filter, Modbus status registers and rejected addresses");
}
