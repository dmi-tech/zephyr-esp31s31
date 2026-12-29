/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Audio Manager: the playing of one server reply (Architecture.xlsx: Emotion,
 * Audio and Lesson Manager feed the Animation Engine).
 *
 * It decides, for the player thread of net_talk.c:
 * - when to start the speaker: AMGR_PREBUFFER frames queued (200 ms), or
 *   AMGR_PREBUFFER_MS after the reply started, whichever comes first;
 * - when to give up: no reply audio for AMGR_WAIT_MS while the reply has not
 *   ended;
 * - what is being heard: the samples handed to the speaker minus the I2S
 *   queue (AMGR_LAG_MS), so the face follows the sound, not the network;
 * - how loud it is: one mouth level (0 closed .. 3 wide) per AMGR_WIN_MS of
 *   reply audio, read back at the moment being heard (lip-sync, plan stage 4);
 * - why it ended: done, stopped (the child talked), overflow, error/time-out.
 *
 *   IDLE --start()--> BUFFERING --ready()--> PLAYING --finish()--> IDLE
 *
 * Portable (no Zephyr headers): times are milliseconds from the caller; the
 * caller keeps one lock when another thread reads it.
 */
#ifndef DMIS31_AUDIO_MGR_H
#define DMIS31_AUDIO_MGR_H

#include <stdbool.h>
#include <stdint.h>

#define AMGR_RATE 16000
#define AMGR_FRAME_MS 20	/* one reply frame */
#define AMGR_PREBUFFER 10	/* frames before the speaker starts: 200 ms */
#define AMGR_PREBUFFER_MS 300	/* or this long after the start */
#define AMGR_WAIT_MS 3000	/* no reply audio this long: give up */
#define AMGR_LAG_MS 40		/* I2S queue between the player and the speaker */
#define AMGR_WIN_MS 40		/* one mouth level */
#define AMGR_WIN_SAMPLES (AMGR_RATE / 1000 * AMGR_WIN_MS)
#define AMGR_LEVELS 64		/* mouth levels kept: 2.56 s, far more than the lag */
#define AMGR_MOUTHS 4

enum amgr_state { AMGR_IDLE, AMGR_BUFFERING, AMGR_PLAYING };
enum amgr_reason { AMGR_DONE, AMGR_STOPPED, AMGR_OVERFLOW, AMGR_ERROR };

struct amgr {
	enum amgr_state state;
	uint32_t turn;
	int64_t start_ms, last_data_ms;
	bool ended, timed_out, overflow;
	uint32_t delivered;		/* samples handed to the speaker */
	uint64_t win_sum;		/* squares of the window being filled */
	uint32_t win_n;
	uint8_t level[AMGR_LEVELS];	/* mouth level of window i % AMGR_LEVELS */
	uint32_t mouths[AMGR_MOUTHS];	/* windows at each level, this reply */
};

extern const char *const amgr_reason_names[4];

void amgr_init(struct amgr *m);
void amgr_start(struct amgr *m, uint32_t turn, int64_t now_ms);
/* The speaker may start with queued frames waiting. */
bool amgr_ready(const struct amgr *m, unsigned queued, int64_t now_ms);
void amgr_playing(struct amgr *m);
/* Reply audio arrived (taken from the queue). */
void amgr_data(struct amgr *m, int64_t now_ms);
/* The reply ended (server turn_end, or a new reply started). */
void amgr_end(struct amgr *m);
/* Frames were thrown away because the queue was full. */
void amgr_overflow(struct amgr *m);
/* No audio for AMGR_WAIT_MS before the end: gives up (and remembers it). */
bool amgr_timed_out(struct amgr *m, int64_t now_ms);
/* n samples handed to the speaker. */
void amgr_played(struct amgr *m, const int16_t *pcm, int n);
/* Milliseconds of reply audio heard so far (0 before the first). */
int32_t amgr_heard_ms(const struct amgr *m);
/* Mouth level 0..3 at ms of the reply, 0 beyond what was played. */
unsigned amgr_mouth_at(const struct amgr *m, int32_t ms);
/* The playing is over: stream_err is the speaker stream's result (0,
 * -ECANCELED when stopped, another error). Back to IDLE.
 */
enum amgr_reason amgr_finish(struct amgr *m, int stream_err);

#endif
