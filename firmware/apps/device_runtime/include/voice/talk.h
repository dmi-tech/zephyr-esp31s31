/*
 * Talk link messages (plain C, shared with the PC harness). The robot opens
 * a WebSocket to the server (net_talk.c), streams the microphone to it while
 * the talk button is held, and plays the server's reply. Field names follow
 * the downlink profile of docs/SWE2_B01 (session_id, turn_id, seq,
 * emotion_timeline, ack); the uplink half is ours. scripts/robot_talk_server.py
 * is the reference server. One message per WebSocket text frame, at most
 * 4096 bytes; PCM in binary frames.
 *
 *   robot  -> server  {"type":"hello","version":1,"device_id":"dmis31-xxxxxx"}
 *   server -> robot   {"type":"welcome","version":1,"session_id":"..."}
 *   robot  -> server  {"type":"ready","version":1,"session_id":"..."}
 *
 * Uplink, per press of the talk button (turn_id = 1, 2, ...):
 *   robot  -> server  {"type":"audio_start","session_id":"...","turn_id":N,
 *                      "format":"pcm_s16le","rate":16000,"channels":1,"frame_ms":20}
 *   robot  -> server  binary frames: PCM signed 16-bit little-endian, mono 16 kHz,
 *                     640 bytes = 20 ms each, no WAV header
 *   robot  -> server  {"type":"audio_end","session_id":"...","turn_id":N,"frames":F,
 *                      "dropped":D,"reason":"release|limit|error"}
 *   server -> robot   {"type":"audio_ack","session_id":"...","turn_id":N,"frames":F}
 *   server -> robot   {"type":"error","code":"..."}  (any time)
 *
 * Reply (downlink), N = the uplink turn it answers:
 *   server -> robot   optional, while it works out the answer (speech recognition,
 *                     LLM): {"type":"thinking","session_id":"...","turn_id":N}
 *                     The robot shows "thinking" for THINK_MS (15 s) from the
 *                     last one, so a long answer can repeat it; one for another
 *                     turn, or during a reply, is ignored. Without it the robot
 *                     shows "thinking" by itself when the microphone stops.
 *   server -> robot   {"type":"turn_start","session_id":"...","turn_id":N,"text":"..."}
 *                     text optional
 *   server -> robot   optional, before the audio:
 *                     {"type":"emotion_timeline","version":1,"session_id":"...",
 *                      "turn_id":N,"seq":1,"events":[{"start_ms":0,"emotion":"happy",
 *                      "intensity":85,"transition_ms":0}, ...]}   1..16 events, start_ms
 *                      strictly rising, transition_ms optional (0..2000, 0: cut)
 *                     or one {"type":"emotion",...,"start_ms":0,"duration_ms":D,
 *                      "transition_ms":0,"emotion":"happy","intensity":85}
 *   robot  -> server  {"type":"ack","session_id":"...","turn_id":N,"seq":1}
 *   server -> robot   binary frames: PCM s16le 16 kHz mono, 640 bytes (the last
 *                     may be shorter, even length); the server paces them at
 *                     about real time after a first burst of 200 ms
 *   server -> robot   {"type":"turn_end","session_id":"...","turn_id":N}
 *   robot  -> server  {"type":"turn_end","session_id":"...","turn_id":N,"played_ms":P,
 *                      "late_blocks":L,"reason":"done|stopped|overflow|error"}
 * The emotion at a moment of the reply is taken from the audio actually
 * played, not from when the frames arrived. Pressing the talk button stops a
 * reply that is playing ("stopped").
 *
 * Strings the robot sends carry ASCII letters, digits, '_' and '-' only (as
 * SWE2 IDs), so it needs no escaping; server text is unescaped on reading
 * (talk_json_str). "dropped" counts frames the robot lost before
 * sending (queue full): the server must not assume continuous audio then.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_TALK_H
#define DMIS31_ROBOT_TALK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TALK_VERSION 1
#define TALK_RATE 16000
#define TALK_FRAME_MS 20
#define TALK_FRAME_SAMPLES (TALK_RATE * TALK_FRAME_MS / 1000)	/* 320 */
#define TALK_FRAME_BYTES (2 * TALK_FRAME_SAMPLES)			/* 640 */
#define TALK_ID_MAX 48		/* session and device ids, with the NUL */
#define TALK_MAX_MS 15000	/* one press sends at most this much */
#define TALK_PATH "/v1/robot"
#define TALK_PORT 8765

/* ASCII letters, digits, '_' or '-', 1..TALK_ID_MAX-1 characters. */
bool talk_id_ok(const char *s);

/* Each writes one message into out and returns its length, or -1 when it
 * does not fit or an id is not valid.
 */
int talk_hello(char *out, size_t n, const char *device_id);
int talk_ready(char *out, size_t n, const char *session);
int talk_audio_start(char *out, size_t n, const char *session, uint32_t turn);
int talk_audio_end(char *out, size_t n, const char *session, uint32_t turn, uint32_t frames,
		   uint32_t dropped, const char *reason);
int talk_ack(char *out, size_t n, const char *session, uint32_t turn, uint32_t seq);
int talk_turn_end(char *out, size_t n, const char *session, uint32_t turn, uint32_t played_ms,
		  uint32_t late, const char *reason);

/* Emotions, in the order of the face clips (samples/dmis31_display/face.c). */
#define TALK_EMOTIONS 16
#define TALK_EVENTS_MAX 16
#define TALK_TIMELINE_MS 60000	/* events start within the first minute */
#define TALK_TRANSITION_MS 2000	/* longest "transition_ms" taken */
extern const char *const talk_emotion_names[TALK_EMOTIONS];
/* index, or -1; also takes "surprised" (= surprise) and "neutral" (= idle) */
int talk_emotion_id(const char *name);

/* A "thinking" message of this session: its turn_id (>= 1) into turn. 0 or -1. */
int talk_parse_thinking(const char *json, size_t n, const char *session, long *turn);

struct talk_timeline {
	uint8_t count;
	uint8_t emotion[TALK_EVENTS_MAX];
	uint8_t intensity[TALK_EVENTS_MAX];
	int32_t start_ms[TALK_EVENTS_MAX];
	uint16_t transition_ms[TALK_EVENTS_MAX];	/* blend into the event; 0: cut */
	int32_t duration_ms;	/* "emotion": back to idle after it; 0: lasts */
};

/* An "emotion_timeline" or "emotion" message for this session and turn into
 * t. 0, or -1 when it is malformed, of another session or turn, or names an
 * unknown emotion.
 */
int talk_parse_timeline(const char *json, size_t n, const char *session, long turn,
			struct talk_timeline *t);
/* Emotion at ms into the reply: idle (0) before the first event and after a
 * single emotion's duration.
 */
int talk_emotion_at(const struct talk_timeline *t, int32_t ms);
/* Index of the event in force at ms, or -1 (before the first, after a single
 * emotion's duration).
 */
int talk_event_at(const struct talk_timeline *t, int32_t ms);

/* Flat JSON lookups in a server message (no nesting needed). The string
 * value of key goes to out, unescaped (\" \\ \/ \b \f \n \r \t; \uXXXX
 * gives the ASCII character, '?' beyond ASCII); it fails when it does not fit
 * or is malformed.
 * Return 0, or -1 when the key is missing or of another type.
 */
int talk_json_str(const char *json, size_t n, const char *key, char *out, size_t cap);
int talk_json_int(const char *json, size_t n, const char *key, long *val);

/* "host" or "host:port" -> host and port (TALK_PORT by default). 0 or -1. */
int talk_parse_server(const char *s, char *host, size_t cap, int *port);

#endif
