/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#ifdef CONFIG_DMIS31_AUDIO_CHECK
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Network owns arm, next, finish and the receipt. Audio uses a separate
 * buffer and only writes counters. Display counters belong to the UI. */
bool check_audio_arm(const char *token);
bool check_audio_active(void);
/* Numeric v3 observations. Only the session thread can set the first exit.
 * Values are wire identifiers from the voice contract, not errno aliases. */
enum check_exit {
    CHECK_ENCODE = 1, CHECK_WRITE, CHECK_CLOSE, CHECK_READ, CHECK_GAP,
    CHECK_REJECT, CHECK_CARRIER, CHECK_REPLY_TIMEOUT, CHECK_PLAY_TIMEOUT,
    CHECK_PLAY_QUEUE, CHECK_INPUT, CHECK_START, CHECK_AUDIO,
};
void check_audio_exit(enum check_exit cause, int err, unsigned peer);
void check_audio_write(unsigned elapsed);
void check_audio_ack(unsigned elapsed);
void check_audio_sent(unsigned frames);
/* Observe the real idle gate, without recalculating or changing its decision. */
void check_audio_onset(const int16_t *pcm, size_t samples, unsigned loud, bool opened);
void check_audio_input(unsigned queued, unsigned voiced, unsigned quiet,
                       const int16_t *pcm, size_t samples);
void check_audio_end(bool sent);
bool check_audio_expired(void);
void check_audio_cancel(void);
/* False withholds the period entirely while waiting for a local marker. */
bool check_audio_capture(int16_t *out, const int16_t *mic, size_t samples);
void check_audio_played(void);
void check_audio_drained(unsigned samples, unsigned late, unsigned empty, unsigned longest);
void check_audio_text(bool reply, const uint8_t *text, size_t n);
void check_audio_rendered(unsigned mouth, unsigned pose, bool caption,
                          unsigned face_ms, unsigned caption_ms);
bool check_audio_needs_update(void);
bool check_audio_next(void);
void check_audio_finish(const char *stage, int error, bool cancelled);
const char *check_audio_receipt(void);
int hw_check_echo(unsigned *score, bool (*stop)(void));
#endif
