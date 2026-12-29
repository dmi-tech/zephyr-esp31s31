/*
 * Noise suppressor for the microphone (R-A04), plain C shared with the PC
 * harness: 20 ms frames, 10 ms steps, 512-point FFT. Each frequency bin keeps
 * a running estimate of the steady noise and is turned down by up to the
 * chosen number of dB where it holds little else (decision-directed Wiener
 * gain, which avoids "musical" tones). It removes steady noise (fan, hiss),
 * not other voices or a TV.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_DENOISE_H
#define DMIS31_ROBOT_DENOISE_H

#include <stdint.h>

#define NR_HOP 160	/* 10 ms at 16 kHz; also the delay it adds */
#define NR_FFT 512
#define NR_BINS (NR_FFT / 2 + 1)

struct denoise {
	float floor;			/* lowest gain, 1 = off */
	int hops;
	int16_t last[NR_HOP];		/* previous input step */
	float tail[NR_HOP];		/* overlap of the previous output */
	float noise[NR_BINS], gain[NR_BINS], snr[NR_BINS];
	float re[NR_FFT], im[NR_FFT];	/* work */
};

/* max_db 0 (off) .. 20. Call before every stream. The first 80 ms set the
 * first noise estimate.
 */
void denoise_init(struct denoise *d, int max_db);
void denoise_step(struct denoise *d, int16_t pcm[NR_HOP]);	/* in place */

#endif
