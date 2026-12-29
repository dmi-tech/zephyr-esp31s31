/*
 * Talk over Ethernet (image dmis31-robot-net, net.conf): while the talk
 * button is held, the microphone goes to a WebSocket server on the LAN as
 * 16 kHz PCM (messages in talk.h, reference server
 * scripts/robot_talk_server.py). Plain ws:// for now: no TLS yet, so use it
 * on the development LAN only, and with adult voices until the consent and
 * retention rules of SWE2 are settled.
 *
 * Threads: "talk" (priority 4, as the listener) runs the microphone and puts
 * 20 ms frames into a queue in PSRAM (1.3 s); "net" (priority 10) keeps the
 * connection (DHCP, connect, hello/welcome/ready, ping every 15 s, back-off
 * 1..30 s) and sends what is queued. A slow network therefore drops frames
 * (counted in audio_end) instead of stalling the I2S receiver.
 *
 * The server address is kept in /SD:/ROBOT/TALK.TXT ("host[:port]", numeric
 * IPv4: the image has no DNS). While talk mode is on (default when an
 * address is set), the talk button belongs to the link and the lesson gets
 * no button events; "talk off" gives it back.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_NET_TALK_H
#define DMIS31_ROBOT_NET_TALK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* After hw_init() (reads TALK.TXT from the SD card). */
void net_talk_init(void);
/* Talk mode: the talk button streams to the server. */
bool net_talk_mode(void);
void net_talk_set_mode(bool on);
/* "host[:port]"; saved to the SD card. 0, -EINVAL, or the SD error (the
 * address is used anyway).
 */
int net_talk_set_server(const char *s);
/* Button pressed (true) or released (false); also "talk send". */
void net_talk_press(bool down);
/* Several lines about the link, one call of line() each ("talk status"; the
 * shell command "talk" is registered here).
 */
void net_talk_status(void (*line)(const char *s));
/* What a face should show now, from the Emotion Manager (emotion.h):
 * "listen" while the microphone streams, "thinking" until the reply starts
 * (15 s at most after the last "thinking"), during a reply the timeline
 * event at the moment being heard ("speaking" without a timeline), with its
 * intensity and transition_ms; "offline" while a server is set but not
 * connected; emotion -1 otherwise.
 */
struct emo_view;
void net_talk_emotion(struct emo_view *v);
/* Its emotion alone, as an index into talk_emotion_names, or -1. */
int net_talk_face(void);
/* Mouth level 0 (closed) .. 3 (wide) of the reply audio being heard, from the
 * Audio Manager (audio_mgr.h); -1 when no reply plays. For lip-sync. heard_ms
 * (may be NULL) gets the milliseconds of the reply heard so far.
 */
int net_talk_mouth(int32_t *heard_ms);

/* printk of one whole line, not mixed with another thread's net_talk_log(). */
__attribute__((format(printf, 1, 2))) void net_talk_log(const char *fmt, ...);

#endif
