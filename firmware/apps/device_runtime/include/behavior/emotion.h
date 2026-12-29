/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Emotion Manager: decides which emotion the face shows during a talk turn.
 *
 * "The server decides the emotion, the robot decides how to show it"
 * (Architecture.xlsx). The inputs are what happens in a turn (button held,
 * server thinking, reply audio heard so far, link up or down); the output is
 * one {emotion, intensity, transition_ms} that the display (and later the
 * Animation Engine) draws.
 *
 *   IDLE --listen()--> LISTEN --think()--> THINK --reply_start()--> REPLY
 *     ^                  |  (no audio)       | 15 s, no reply        |
 *     +------------------+-------------------+-----reply_end()-------+
 *
 * - LISTEN: "listen". A new listen() also cuts a reply short.
 * - THINK: "thinking", for at most EMO_THINK_MS after the last think() (the
 *   mic closing or a server "thinking" message). think() counts only while
 *   the reply is awaited (also after THINK timed out); it is ignored while the
 *   child talks or a reply plays.
 * - REPLY: the timeline event in force at the audio heard (heard()), with its
 *   intensity and transition_ms; "speaking" when the reply has no timeline;
 *   idle before the first event and after a single emotion's duration.
 * - reply_end() ends REPLY, and THINK when the reply brought no audio, but not
 *   LISTEN: when the child talks over a reply, the player finishes after
 *   listen() and must not clear "listen".
 * - Outside a turn: none (the screen keeps its own face), or "offline" when the
 *   talk link is wanted but down.
 *
 * Portable (no Zephyr headers): time comes in as milliseconds, and the caller
 * keeps one lock around every call (several threads feed it).
 */
#ifndef DMIS31_EMOTION_H
#define DMIS31_EMOTION_H

#include <stdbool.h>
#include <stdint.h>

#include "talk.h"

#define EMO_THINK_MS 15000	/* "thinking" at most this long after the last think() */
#define EMO_INTENSITY 70	/* intensity of the faces the robot picks itself */

enum emo_state { EMO_IDLE, EMO_LISTEN, EMO_THINK, EMO_REPLY };

struct emo_view {
	int emotion;		/* index into talk_emotion_names, -1: none */
	uint8_t intensity;	/* 0..100 */
	uint16_t transition_ms;	/* blend from the previous emotion; 0: cut */
	uint32_t seq;		/* +1 each time emotion changes */
};

struct emo_mgr {
	enum emo_state state;
	int64_t think_since;
	bool waiting;		/* a turn was sent, its reply has not started */
	struct talk_timeline tl;	/* count 0: none, "speaking" */
	int32_t heard_ms;
	bool link_wanted, link_up;
	struct emo_view last;
};

void emo_init(struct emo_mgr *m);
void emo_listen(struct emo_mgr *m);
/* The mic closed: thinking when there was audio, else back to idle. */
void emo_listen_end(struct emo_mgr *m, bool got_audio, int64_t now_ms);
/* The server is thinking (it checked the turn); false when ignored. */
bool emo_think(struct emo_mgr *m, int64_t now_ms);
void emo_reply_start(struct emo_mgr *m);
void emo_timeline(struct emo_mgr *m, const struct talk_timeline *tl);
void emo_heard(struct emo_mgr *m, int32_t ms);
void emo_reply_end(struct emo_mgr *m);
void emo_link(struct emo_mgr *m, bool wanted, bool up);

/* What to show now; updates seq when the emotion changed since the last call. */
struct emo_view emo_get(struct emo_mgr *m, int64_t now_ms);

#endif
