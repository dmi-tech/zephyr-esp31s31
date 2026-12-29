/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "tts.h"
#include "prompts.h"
#include "readings.h"

static int fail_mode;

static int read_part(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    if (fail_mode == 1 || fseek(ctx, off, SEEK_SET)) return -1;
    int got = (int)fread(buf, 1, n, ctx);
    if (fail_mode == 2 && off == 16 && got >= 24) memset((uint8_t *)buf + 16, 0, 4);
    return got;
}

static void check(const struct vpk *p, const char *s)
{
    assert(tts_covers(p, s));
    struct tts t;
    tts_begin(&t, p, s, NULL, NULL);
    int16_t pcm[320];
    int n, nonzero = 0;
    while ((n = tts_read(&t, pcm, 320)) > 0)
        for (int i = 0; i < n; i++) nonzero |= pcm[i];
    assert(!n && nonzero && t.st.spoken && !t.st.missing);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    struct vpk pack;
    FILE *input = fopen(argv[1], "rb");
    const struct vpk_io io = {input, read_part};
    assert(input && !vpk_open(&pack, &io));
    for (int i = 0; i < THEME_N; i++) check(&pack, THEMES[i].word);
    int lines = sizeof(readings) / sizeof(readings[0]);
    for (int i = 0; i < lines; ++i) check(&pack, readings[i].line);
    assert(!tts_covers(&pack, "quuxzzbogus"));
    printf("OK VPK %u clips, %d cards, %d story sentences, zero missing\n", pack.count, THEME_N, lines);
    struct tts t;
    int16_t out[320];
    tts_begin(&t, &pack, THEMES[0].word, NULL, NULL);
    fail_mode = 1;
    while (tts_read(&t, out, 320) > 0) {}
    assert(t.st.missing);
    vpk_close(&pack);
    fail_mode = 2;
    assert(vpk_open(&pack, &io) < 0);
    fclose(input);
}
