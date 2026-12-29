/* Noise suppressor, see denoise.h. SPDX-License-Identifier: Apache-2.0 */
#include <math.h>
#include <string.h>

#include "denoise.h"

#define LEARN_HOPS 8
#define PI_F 3.14159265f

static float tw_c[NR_FFT / 2], tw_s[NR_FFT / 2], win[2 * NR_HOP];

static void tables(void)
{
	if (win[NR_HOP] != 0) {
		return;
	}
	for (int i = 0; i < NR_FFT / 2; i++) {
		tw_c[i] = cosf(2 * PI_F * i / NR_FFT);
		tw_s[i] = -sinf(2 * PI_F * i / NR_FFT);
	}
	/* square root of Hann, used twice: the overlapping halves add up to 1 */
	for (int i = 0; i < 2 * NR_HOP; i++) {
		win[i] = sinf(PI_F * (i + 0.5f) / (2 * NR_HOP));
	}
}

static void fft(float *re, float *im)
{
	for (int i = 1, j = 0; i < NR_FFT; i++) {
		int bit = NR_FFT >> 1;

		for (; j & bit; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			float t = re[i];

			re[i] = re[j];
			re[j] = t;
			t = im[i];
			im[i] = im[j];
			im[j] = t;
		}
	}
	for (int len = 2; len <= NR_FFT; len <<= 1) {
		int half = len / 2, step = NR_FFT / len;

		for (int i = 0; i < NR_FFT; i += len) {
			for (int k = 0; k < half; k++) {
				int a = i + k, b = a + half;
				float c = tw_c[k * step], s = tw_s[k * step];
				float xr = re[b] * c - im[b] * s, xi = re[b] * s + im[b] * c;

				re[b] = re[a] - xr;
				im[b] = im[a] - xi;
				re[a] += xr;
				im[a] += xi;
			}
		}
	}
}

void denoise_init(struct denoise *d, int max_db)
{
	tables();
	memset(d, 0, sizeof(*d));
	max_db = max_db < 0 ? 0 : max_db > 20 ? 20 : max_db;
	d->floor = powf(10.0f, (float)-max_db / 20);
}

/* Gain of one bin from its power p. */
static float bin_gain(struct denoise *d, int k, float p)
{
	if (d->hops <= LEARN_HOPS) {
		d->noise[k] += (p - d->noise[k]) / (float)d->hops;
		d->gain[k] = d->floor;
		return d->floor;
	}
	float n = d->noise[k] + 1e-3f, post = p / n;

	/* steady parts follow in about 0.3 s; loud ones lift it by 1 dB/s */
	if (post < 3) {
		d->noise[k] = n * (1 + 0.03f * (post - 1));
	} else {
		d->noise[k] = n * 1.0023f;
	}
	float now = post > 1 ? post - 1 : 0;
	float prio = 0.94f * d->snr[k] + 0.06f * now;
	float g = prio / (1 + prio);

	d->snr[k] = g * g * post;
	d->gain[k] = g > d->floor ? g : d->floor;
	return d->gain[k];
}

void denoise_step(struct denoise *d, int16_t pcm[NR_HOP])
{
	if (d->floor >= 1) {
		return;
	}
	float *re = d->re, *im = d->im;

	for (int i = 0; i < NR_HOP; i++) {
		re[i] = d->last[i] * win[i];
		re[NR_HOP + i] = pcm[i] * win[NR_HOP + i];
	}
	memcpy(d->last, pcm, sizeof(d->last));
	memset(&re[2 * NR_HOP], 0, (NR_FFT - 2 * NR_HOP) * sizeof(float));
	memset(im, 0, NR_FFT * sizeof(float));
	fft(re, im);
	d->hops += d->hops <= LEARN_HOPS;
	for (int k = 0; k < NR_BINS; k++) {
		float g = bin_gain(d, k, re[k] * re[k] + im[k] * im[k]);

		re[k] *= g;
		im[k] *= -g;	/* conjugate: the forward FFT then inverts */
		if (k > 0 && k < NR_FFT / 2) {
			re[NR_FFT - k] = re[k];
			im[NR_FFT - k] = -im[k];
		}
	}
	fft(re, im);
	for (int i = 0; i < NR_HOP; i++) {
		long v = lrintf(d->tail[i] + re[i] * win[i] / NR_FFT);

		pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		d->tail[i] = re[NR_HOP + i] * win[NR_HOP + i] / NR_FFT;
	}
}
