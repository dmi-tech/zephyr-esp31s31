/*
 * Energy voice activity detector (plan 2.5, R-A05): tells when the child
 * starts and stops speaking, in 20 ms frames of 16 kHz audio.
 *
 *  - the first VAD_CAL_MS after vad_init() measure the room: the noise floor
 *    is the mean of their quietest third, because children answer right after
 *    the beep; then these frames go through the detector as well;
 *  - then the noise floor follows the quiet frames (fast down, slow up);
 *  - speech starts after VAD_START_MS above floor + margin (and above an
 *    absolute minimum, so a silent room does not trigger on hiss); a quieter
 *    frame takes one frame off the count, so the stop in "apple" is bridged;
 *  - speech ends after VAD_HANG_MS below floor + margin/2 (hysteresis), or
 *    at VAD_MAX_MS;
 *  - very short bursts (a knock, a click) are dropped: < VAD_MIN_MS of loud
 *    frames ("dog" has about 160 ms, measured in R-A05).
 *
 * Offline there is no recogniser: vad_score() turns the utterance length and
 * loudness into a rough 0..100 "you said something" score for the lesson
 * (EV_VOICE); a pronunciation score needs the server (R-S04).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_VAD_H
#define DMIS31_ROBOT_VAD_H

#include <stdbool.h>
#include <stdint.h>

#define VAD_FRAME 320		/* 20 ms at 16 kHz */
#define VAD_MARGIN_CDB 800	/* speech: 8 dB above the noise floor */
#define VAD_MIN_CDB (-5200)	/* and above -52 dBFS */
#define VAD_START_MS 80
#define VAD_HANG_MS 400
#define VAD_MIN_MS 120
#define VAD_MAX_MS 5000
#define VAD_CAL_MS 300

enum vad_event { VAD_NONE, VAD_START, VAD_END, VAD_DROP };

struct vad {
	int floor_cdb;
	int above_ms, below_ms;
	bool speaking;
	int speech_ms;		/* current utterance */
	int peak_cdb;
	long sum_cdb;		/* for the mean level of the utterance */
	int frames;
	int last_cdb;		/* level of the last frame */
	int cal_ms;		/* calibration time so far */
	int16_t cal[VAD_CAL_MS / 20];	/* their levels */
	int loud_ms;		/* frames above the start level, this utterance */
	/* result of the last finished utterance */
	int utt_ms, utt_peak_cdb, utt_mean_cdb;
};

void vad_init(struct vad *v);
/* Feeds one VAD_FRAME of samples; returns an event. */
enum vad_event vad_feed(struct vad *v, const int16_t *frame);
/* 0..100 for the last utterance: 0 when nothing usable was said. */
int vad_score(const struct vad *v, int expected_ms);

#endif
