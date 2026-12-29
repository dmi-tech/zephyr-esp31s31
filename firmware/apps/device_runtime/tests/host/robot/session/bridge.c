/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/sys/byteorder.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "bridge.h"
#include "panel.h"

static int channel;
static FILE *track;
static uint32_t next_sample;

static void transfer(uint8_t *data, size_t n, bool send)
{
    while (n) {
        ssize_t count = send ? write(channel, data, n) : read(channel, data, n);
        if (count < 0 && errno == EINTR) continue;
        REQUIRE(count > 0);
        n -= count;
        data += count;
    }
}

void bridge_open(uint8_t sid[16])
{
    const char *fd = getenv("S31_STREAM");
    REQUIRE(fd && (channel = atoi(fd)) > STDERR_FILENO);
    transfer(sid, 16, false);
    track = fopen("voice.pcm", "wb");
    REQUIRE(track);
}

void bridge_write(const uint8_t *data, int len)
{
    uint8_t packet[2 + DMI_VOICE_MAX];
    REQUIRE(len >= DMI_VOICE_HEADER && len <= DMI_VOICE_MAX);
    sys_put_be16(len, packet);
    memcpy(packet + 2, data, len);
    transfer(packet, len + 2, true);
}

int bridge_read(uint8_t *data)
{
    transfer(data, 2, false);
    unsigned n = sys_get_be16(data);
    REQUIRE(n >= DMI_VOICE_HEADER && n <= DMI_VOICE_MAX);
    transfer(data, n, false);
    return n;
}

void bridge_sound(const int16_t *pcm, unsigned count)
{
    unsigned at = k_uptime_get_32() * (DMI_AUDIO_HZ / MSEC_PER_SEC);
    if (at > next_sample + DMI_VOICE_SAMPLES) {
        REQUIRE(!fseek(track, at * sizeof(*pcm), SEEK_SET));
        next_sample = at;
    }
    REQUIRE(fwrite(pcm, sizeof(*pcm), count, track) == count);
    next_sample += count;
}

bool bridge_input(int16_t *pcm, unsigned question, unsigned block)
{
    static FILE *input;
    if (block == 1) {
        if (input) fclose(input);
        input = fopen(question ? "followup.pcm" : "question.pcm", "rb");
        REQUIRE(input);
    }
    size_t count = fread(pcm, sizeof(*pcm), DMI_VOICE_SAMPLES, input);
    REQUIRE(count == DMI_VOICE_SAMPLES || (!count && feof(input)));
    if (!count) memset(pcm, 0, DMI_AUDIO_FRAME_BYTES);
    bridge_sound(pcm, DMI_VOICE_SAMPLES);
    return count > 0;
}

void bridge_finish(void)
{
    REQUIRE(!fclose(track));
    close(channel);
}
