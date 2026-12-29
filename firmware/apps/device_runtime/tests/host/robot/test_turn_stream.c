/* SPDX-License-Identifier: Apache-2.0 */
/* Deterministic DMA, network and user events. No microphone or speaker I/O. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "turn_stream.h"

enum { FRAME = DMI_AUDIO_FRAME_BYTES / sizeof(int16_t), BLOCK = FRAME / 2 };
enum scenario {
    NORMAL, LATE_DONE, IMMEDIATE_REPLY, STOP_RECEIVING, STOP_SPEAKING,
    DISCONNECTED, RX_ERROR, EARLY_RX, SHORT_RX, FULL_QUEUE, TX_ERROR, EARLY_TX
};
static enum scenario test;
static struct turn_stream worker;
static bool active, recording, speaking;
static int turn, received, played, sent, drained, gaps;

static bool running(void) { return active; }

static bool push(const int16_t *frame)
{
    assert(recording && !speaking && frame[0] == turn + 1);
    received++;
    return test != FULL_QUEUE;
}

static bool pull(int16_t *frame)
{
    assert(!recording && speaking);
    if (sent >= 2) return false;
    if (test == LATE_DONE && sent == 1 && !gaps) {
        /* DONE and a final frame arrive just after an empty queue read. */
        atomic_store(&worker.phase, TURN_END);
        gaps++;
        return false;
    }
    for (int i = 0; i < FRAME; i++) frame[i] = sent * FRAME + i;
    sent++;
    return true;
}

static int listen_stream(int limit, int (*sink)(void *, const int16_t *, int), void *ctx)
{
    assert(limit >= DMI_AUDIO_FRAME_MS && !recording && !speaking && turn == drained);
    assert(atomic_load(&worker.phase) == TURN_RX);
    if (test == RX_ERROR) return -EIO;
    if (test == EARLY_RX) return 0;
    recording = true;
    int16_t frame[FRAME] = {turn + 1};
    if (test == STOP_RECEIVING) active = false;
    int rc = sink(ctx, frame, test == SHORT_RX ? FRAME - 1 : FRAME);
    if (rc >= 0) {
        atomic_store(&worker.phase, test == IMMEDIATE_REPLY ? TURN_END : TURN_WAIT);
        assert(sink(ctx, frame, FRAME) == -ECANCELED);
    }
    recording = false;
    return DMI_AUDIO_FRAME_MS;
}

static int speak_stream(int (*src)(void *, int16_t *, int), void *ctx)
{
    assert(!recording && !speaking);
    assert(atomic_load(&worker.phase) == TURN_TX || atomic_load(&worker.phase) == TURN_END);
    if (test == TX_ERROR) return -EIO;
    if (test == EARLY_TX) return 0;
    int16_t pcm[BLOCK];
    speaking = true;
    sent = 0;
    gaps = 0;
    int count = 0;
    for (;;) {
        int n = src(ctx, pcm, BLOCK);
        if (n < 0) {
            assert(n == -EAGAIN && src(ctx, pcm, 0) == -EAGAIN);
            assert(test == LATE_DONE && count == FRAME && gaps == 1);
            continue;
        }
        if (!n) {
            assert(src(ctx, pcm, 0) == 0);
            break;
        }
        assert(n == BLOCK && count < FRAME * 2);
        for (int i = 0; i < n; i++) assert(pcm[i] == count++);
        if (test == STOP_SPEAKING) active = false;
        if (count == 2 * FRAME) atomic_store(&worker.phase, TURN_END);
    }
    assert(count == (test == STOP_SPEAKING ? BLOCK : FRAME * 2));
    played += count;
    speaking = false;
    drained++;
    return 0;
}

static void wait_direction(void)
{
    assert(!recording && !speaking);
    if (atomic_load(&worker.phase) == TURN_WAIT) {
        if (test == DISCONNECTED) active = false;
        else atomic_store(&worker.phase, TURN_TX);
    } else {
        assert(atomic_load(&worker.phase) == TURN_QUIET && drained == turn + 1);
        if (++turn == 64) active = false;
        else atomic_store(&worker.phase, TURN_RX);
    }
}

int main(void)
{
    worker.running = running;
    worker.capture = push;
    worker.play = pull;
    worker.wait = wait_direction;
    worker.listen = listen_stream;
    worker.speak = speak_stream;
    const int results[] = {0, 0, 0, 0, 0, 0, -EIO, -EIO, -EMSGSIZE, -ENOBUFS, -EIO, -EIO};
    for (test = NORMAL; test <= EARLY_TX; test++) {
        turn = received = played = drained = 0;
        active = true;
        atomic_store(&worker.phase, TURN_RX);
        assert(turn_stream_run(&worker) == results[test]);
        if (test <= IMMEDIATE_REPLY) {
            assert(turn == 64 && received == 64 && played == 64 * FRAME * 2);
        } else if (test == STOP_SPEAKING) {
            assert(received == 1 && played == BLOCK);
        } else {
            assert(played == 0);
        }
        assert(!recording && !speaking);
    }
    puts("alternating streams: 192 simulated turns and 9 stop, disconnect or fault cases");
    return 0;
}
