/* Energy VAD, see vad.h. SPDX-License-Identifier: Apache-2.0 */
#include <string.h>

#include "audio.h"
#include "vad.h"

#define FRAME_MS 20

void vad_init(struct vad *v)
{
	memset(v, 0, sizeof(*v));
	v->floor_cdb = -7000;
	v->last_cdb = -9600;
}

static enum vad_event detect(struct vad *v, int cdb);

/* Floor from the quietest third of the calibration frames, then detection on
 * all of them. Shorter than VAD_HANG_MS, so only a start can come out.
 */
static enum vad_event calibrated(struct vad *v)
{
	enum { N = VAD_CAL_MS / FRAME_MS, LOW = N / 3 };
	int16_t s[N];
	long sum = 0;
	enum vad_event ev = VAD_NONE;

	memcpy(s, v->cal, sizeof(s));
	for (int i = 0; i < LOW; i++) {
		for (int k = i + 1; k < N; k++) {
			if (s[k] < s[i]) {
				int16_t t = s[i];

				s[i] = s[k];
				s[k] = t;
			}
		}
		sum += s[i];
	}
	v->floor_cdb = (int)(sum / LOW);
	for (int i = 0; i < N; i++) {
		if (detect(v, v->cal[i]) == VAD_START) {
			ev = VAD_START;
		}
	}
	return ev;
}

enum vad_event vad_feed(struct vad *v, const int16_t *frame)
{
	int cdb = audio_rms_cdb(frame, VAD_FRAME);

	v->last_cdb = cdb;
	if (v->cal_ms < VAD_CAL_MS) {
		v->cal[v->cal_ms / FRAME_MS] = (int16_t)cdb;
		v->cal_ms += FRAME_MS;
		return v->cal_ms < VAD_CAL_MS ? VAD_NONE : calibrated(v);
	}
	return detect(v, cdb);
}

static enum vad_event detect(struct vad *v, int cdb)
{
	int on = v->floor_cdb + VAD_MARGIN_CDB, off = v->floor_cdb + VAD_MARGIN_CDB / 2;

	if (on < VAD_MIN_CDB) {
		on = VAD_MIN_CDB;
	}
	if (off < VAD_MIN_CDB - 300) {
		off = VAD_MIN_CDB - 300;
	}
	if (!v->speaking) {
		/* noise floor: follows quiet frames, falls fast, rises slowly */
		if (cdb < v->floor_cdb) {
			v->floor_cdb += (cdb - v->floor_cdb) / 4;
		} else if (cdb < on) {
			v->floor_cdb += 10;	/* +0.1 dB per frame = 5 dB/s */
		}
		if (cdb >= on) {
			v->above_ms += FRAME_MS;
		} else if (v->above_ms > 0) {
			v->above_ms -= FRAME_MS;
		}
		if (v->above_ms >= VAD_START_MS) {
			v->speaking = true;
			v->speech_ms = v->above_ms;
			v->loud_ms = v->above_ms;
			v->below_ms = 0;
			v->peak_cdb = cdb;
			v->sum_cdb = (long)cdb * (v->above_ms / FRAME_MS);
			v->frames = v->above_ms / FRAME_MS;
			return VAD_START;
		}
		return VAD_NONE;
	}
	v->speech_ms += FRAME_MS;
	v->loud_ms += cdb >= on ? FRAME_MS : 0;
	if (cdb >= off) {
		v->below_ms = 0;
		v->sum_cdb += cdb;
		v->frames++;
		if (cdb > v->peak_cdb) {
			v->peak_cdb = cdb;
		}
	} else {
		v->below_ms += FRAME_MS;
	}
	if (v->below_ms >= VAD_HANG_MS || v->speech_ms >= VAD_MAX_MS) {
		int ms = v->speech_ms - v->below_ms;

		v->speaking = false;
		v->above_ms = 0;
		if (v->loud_ms < VAD_MIN_MS) {
			return VAD_DROP;
		}
		v->utt_ms = ms;
		v->utt_peak_cdb = v->peak_cdb;
		v->utt_mean_cdb = v->frames ? (int)(v->sum_cdb / v->frames) : -9600;
		return VAD_END;
	}
	return VAD_NONE;
}

int vad_score(const struct vad *v, int expected_ms)
{
	if (v->utt_ms < VAD_MIN_MS) {
		return 0;
	}
	/* length: full marks from half to twice the expected length */
	int len = 100;

	if (expected_ms > 0) {
		if (v->utt_ms < expected_ms / 2) {
			len = v->utt_ms * 200 / expected_ms;
		} else if (v->utt_ms > expected_ms * 2) {
			len = 100 - (v->utt_ms - expected_ms * 2) * 50 / (expected_ms * 2);
		}
	}
	/* loudness: -40 dBFS or louder is clear */
	int loud = (v->utt_mean_cdb + 5500) * 100 / 1500;

	len = len < 0 ? 0 : len > 100 ? 100 : len;
	loud = loud < 0 ? 0 : loud > 100 ? 100 : loud;
	return (len * 7 + loud * 3) / 10;
}
