/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* RFC 6455 sections 5.2 and 5.3. Only complete client binary messages.
 * Preserve the exact Opus packets, with independent masks and boundaries.
 * The session thread is the sole writer of the underlying TLS stream. */
struct voice_batch {
    uint8_t bytes[CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN];
    size_t used;
    unsigned frames;
    int64_t started;
};

enum { VOICE_MASK_BYTES = 4, VOICE_SHORT_LIMIT = 126 };

static inline size_t voice_message_bytes(size_t len)
{
    return (len < VOICE_SHORT_LIMIT ? 2U : 4U) + VOICE_MASK_BYTES + len;
}

static inline bool voice_batch_due(const struct voice_batch *b, int64_t now)
{
    return b->frames && (b->frames >= CONFIG_DMIS31_UPLINK_FRAMES ||
           now - b->started >= CONFIG_DMIS31_UPLINK_FRAMES * DMI_AUDIO_FRAME_MS);
}

static inline int voice_append(struct voice_batch *b, const uint8_t *data, size_t len,
                               const uint8_t key[VOICE_MASK_BYTES], int64_t now)
{
    if (!len || len > UINT16_MAX || voice_message_bytes(len) > sizeof b->bytes - b->used)
        return -EMSGSIZE;
    uint8_t *p = b->bytes + b->used;
    *p++ = 0x82; /* FIN, binary */
    if (len < VOICE_SHORT_LIMIT) {
        *p++ = 0x80 | len;
    } else {
        *p++ = 0x80 | VOICE_SHORT_LIMIT;
        *p++ = len >> 8;
        *p++ = len;
    }
    memcpy(p, key, VOICE_MASK_BYTES);
    p += VOICE_MASK_BYTES;
    for (size_t i = 0; i < len; ++i) p[i] = data[i] ^ key[i % VOICE_MASK_BYTES];
    if (!b->frames) b->started = now;
    b->used += voice_message_bytes(len);
    ++b->frames;
    return 0;
}

static inline void voice_discard(struct voice_batch *b)
{
    memset(b->bytes, 0, b->used);
    b->used = b->frames = 0;
    b->started = 0;
}
