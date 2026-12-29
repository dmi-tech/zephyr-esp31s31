/* SPDX-License-Identifier: Apache-2.0 */
#include "turn_stream.h"
#include <errno.h>
#include <limits.h>
#include <string.h>

enum { SAMPLES = DMI_AUDIO_FRAME_BYTES / sizeof(int16_t) };
struct stream_buffer {
    struct turn_stream *port;
    int16_t pcm[SAMPLES];
    int used, error;
    bool ended;
};

static int capture(void *ctx, const int16_t *pcm, int count)
{
    struct stream_buffer *io = ctx;
    if (!io->port->running() || atomic_load(&io->port->phase) != TURN_RX)
        return -ECANCELED;
    if (count != SAMPLES) io->error = -EMSGSIZE;
    else if (!io->port->capture(pcm)) io->error = -ENOBUFS;
    return io->error;
}

/* The legacy speaker asks for 10 ms at a time. On an empty read it calls
 * again with count=0 to tell a short network gap from the end of the reply. */
static int play(void *ctx, int16_t *pcm, int count)
{
    struct stream_buffer *io = ctx;
    if (!io->port->running() || io->ended) return 0;
    if (!count) return -EAGAIN;
    if (io->used == SAMPLES) {
        /* Observe DONE before checking the queue. A concurrent final frame
         * must never be lost between the empty read and the zero-size poll. */
        bool final = atomic_load(&io->port->phase) == TURN_END;
        if (!io->port->play(io->pcm)) {
            io->ended = final;
            return final ? 0 : -EAGAIN;
        }
        io->used = 0;
    }
    if (count > SAMPLES - io->used) count = SAMPLES - io->used;
    memcpy(pcm, &io->pcm[io->used], count * sizeof(*pcm));
    io->used += count;
    return count;
}

int turn_stream_run(struct turn_stream *port)
{
    struct stream_buffer io = {.port = port, .used = SAMPLES};
    while (port->running()) {
        int rc;
        switch (atomic_load(&port->phase)) {
        case TURN_RX:
            /* The session sets the deadline. Avoid signed overflow in the
             * hardware driver's millisecond loop, even for offline listening. */
            rc = port->listen(INT_MAX - DMI_AUDIO_FRAME_MS, capture, &io);
            if (io.error) return io.error;
            if (rc < 0) return rc;
            if (port->running() && atomic_load(&port->phase) == TURN_RX)
                return -EIO; /* a short read must not submit a truncated turn */
            break;
        case TURN_TX:
        case TURN_END:
            io.ended = false;
            rc = port->speak(play, &io);
            memset(io.pcm, 0, sizeof(io.pcm));
            if (rc < 0) return rc;
            if (!port->running()) return 0;
            if (!io.ended || io.used != SAMPLES) return -EIO;
            /* hw_spk_stream has flushed the last DMA blocks and stopped TX. */
            atomic_store(&port->phase, TURN_QUIET);
            break;
        case TURN_REARM:
            /* Only the I2S owner may re-enter RX after the previous
             * capture callback returns. No speaker run on empty speech. */
            atomic_store(&port->phase, TURN_RX);
            break;
        case TURN_WAIT:
        case TURN_QUIET:
            port->wait();
            break;
        default:
            return -EINVAL;
        }
    }
    return 0;
}
