/*
 * Audio building blocks of the robot (plan 2.3, P1), plain C shared with the
 * PC harness:
 *   - IMA ADPCM (4:1, the format of the voice pack on the SD card)
 *   - WAV header read/write (PCM 16 bit, and IMA ADPCM for the PC tools)
 *   - levels: RMS in dBFS, 0..100 meter for the listen screen
 *   - gain with a linear ramp, so starting and stopping never click
 *   - test tone, and the x2 resamplers between the app's 16 kHz and the
 *     32 kHz the ES8311 codec runs at
 *
 * Format everywhere: 16 kHz, 16 bit, mono.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_AUDIO_H
#define DMIS31_ROBOT_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_RATE 16000

/* ------------------------------------------------------------ IMA ADPCM */
struct adpcm_state {
	int16_t pred;
	uint8_t index;
};

/* n samples -> n/2 bytes (low nibble first, as in IMA WAV). n even. */
void adpcm_encode(struct adpcm_state *st, const int16_t *pcm, int n, uint8_t *out);
/* nbytes -> 2*nbytes samples. */
void adpcm_decode(struct adpcm_state *st, const uint8_t *in, int nbytes, int16_t *out);

/* ------------------------------------------------------------------ WAV */
struct wav_info {
	uint16_t format;	/* 1 PCM, 0x11 IMA ADPCM */
	uint16_t channels;
	uint32_t rate;
	uint16_t bits;
	uint32_t data_off;	/* first byte of the samples */
	uint32_t data_len;	/* bytes */
};

/* Parses a RIFF/WAVE header in buf (at least the bytes up to "data").
 * Returns 0, or -1 if it is not a WAV this code reads.
 */
int wav_parse(const uint8_t *buf, size_t len, struct wav_info *w);
/* Writes a 44-byte PCM 16-bit mono header for n samples. */
void wav_header_pcm16(uint8_t out[44], uint32_t rate, uint32_t n);

/* --------------------------------------------------------------- levels */
/* RMS of n samples in hundredths of dBFS (-9600 for digital silence). */
int audio_rms_cdb(const int16_t *pcm, int n);
/* 0..100 meter: -60 dBFS -> 0, -10 dBFS -> 100. */
int audio_meter(int cdb);

/* ----------------------------------------------------------------- gain */
struct audio_gain {
	int32_t cur;	/* Q15 */
	int32_t target;
	int32_t step;	/* per sample */
};

void audio_gain_init(struct audio_gain *g, int percent);
/* Ramps to percent (0..100) over ms milliseconds. */
void audio_gain_set(struct audio_gain *g, int percent, int ms);
void audio_gain_apply(struct audio_gain *g, int16_t *pcm, int n);
bool audio_gain_silent(const struct audio_gain *g);

/* ----------------------------------------------------------------- misc */
/* Sine of freq Hz at amp (0..32767); *phase keeps the position (Q32 turns). */
void audio_tone(int16_t *pcm, int n, int freq, int amp, uint32_t *phase);

/* 16 kHz <-> 32 kHz with a 47-tap half-band FIR: flat to 7 kHz (-0.2 dB),
 * below -60 dB from 9.5 kHz. Zero the state before a new stream; the delay is
 * 0.7 ms per direction.
 */
#define AUDIO_HB_LEN 24
struct audio_resamp {
	int16_t h[2 * AUDIO_HB_LEN];	/* history, written twice: always contiguous */
	int16_t c[AUDIO_HB_LEN];	/* centre-tap delay (down only) */
	int pos;
};
void audio_up2(struct audio_resamp *r, const int16_t *in, int n, int16_t *out);	/* 2n out */
void audio_down2(struct audio_resamp *r, const int16_t *in, int n, int16_t *out); /* 2n in */

/* Microphone high-pass: 150 Hz, 4th order Butterworth. Room rumble and mains
 * hum sit below 120 Hz and hid the voice from the VAD (R-A04). Zero the state
 * before a new stream.
 */
struct audio_hpf {
	float s[2][2];
};
void audio_highpass(struct audio_hpf *f, int16_t *pcm, int n);

#endif
