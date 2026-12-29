/* SPDX-License-Identifier: Apache-2.0 */
/* Audio Manager: see audio_mgr.h. */
#include "audio_mgr.h"

#include <errno.h>
#include <string.h>

const char *const amgr_reason_names[4] = {"done", "stopped", "overflow", "error"};

/* Mean square of a window (full scale 32768^2) at -45, -33 and -24 dBFS:
 * below the first the mouth is closed (pauses, breath), above the last it is
 * wide open (stressed syllables of a TTS voice at about -20 dBFS RMS).
 */
static const uint64_t mouth_ms[AMGR_MOUTHS - 1] = {
	33955ULL,	/* 1073741824 * 10^-4.5 */
	538146ULL,	/* 10^-3.3 */
	4274643ULL,	/* 10^-2.4 */
};

void amgr_init(struct amgr *m)
{
	memset(m, 0, sizeof(*m));
}

void amgr_start(struct amgr *m, uint32_t turn, int64_t now_ms)
{
	memset(m, 0, sizeof(*m));
	m->state = AMGR_BUFFERING;
	m->turn = turn;
	m->start_ms = m->last_data_ms = now_ms;
}

bool amgr_ready(const struct amgr *m, unsigned queued, int64_t now_ms)
{
	return m->state == AMGR_BUFFERING &&
	       (queued >= AMGR_PREBUFFER || m->ended ||
		now_ms - m->start_ms >= AMGR_PREBUFFER_MS);
}

void amgr_playing(struct amgr *m)
{
	if (m->state == AMGR_BUFFERING) {
		m->state = AMGR_PLAYING;
	}
}

void amgr_data(struct amgr *m, int64_t now_ms)
{
	m->last_data_ms = now_ms;
}

void amgr_end(struct amgr *m)
{
	m->ended = true;
}

void amgr_overflow(struct amgr *m)
{
	m->overflow = true;
}

bool amgr_timed_out(struct amgr *m, int64_t now_ms)
{
	if (!m->ended && now_ms - m->last_data_ms > AMGR_WAIT_MS) {
		m->ended = m->timed_out = true;
	}
	return m->timed_out;
}

static unsigned mouth_of(uint64_t sum, uint32_t n)
{
	uint64_t mean = n ? sum / n : 0;
	unsigned lv = 0;

	while (lv < AMGR_MOUTHS - 1 && mean >= mouth_ms[lv]) {
		lv++;
	}
	return lv;
}

void amgr_played(struct amgr *m, const int16_t *pcm, int n)
{
	for (int i = 0; i < n; i++) {
		m->win_sum += (uint64_t)((int32_t)pcm[i] * pcm[i]);
		if (++m->win_n == AMGR_WIN_SAMPLES) {
			unsigned lv = mouth_of(m->win_sum, m->win_n);
			uint32_t w = (m->delivered + (uint32_t)i + 1) / AMGR_WIN_SAMPLES - 1;

			m->level[w % AMGR_LEVELS] = (uint8_t)lv;
			m->mouths[lv]++;
			m->win_sum = 0;
			m->win_n = 0;
		}
	}
	m->delivered += (uint32_t)(n > 0 ? n : 0);
}

int32_t amgr_heard_ms(const struct amgr *m)
{
	int32_t ms = (int32_t)(m->delivered / (AMGR_RATE / 1000)) - AMGR_LAG_MS;

	return ms < 0 ? 0 : ms;
}

unsigned amgr_mouth_at(const struct amgr *m, int32_t ms)
{
	uint32_t done = m->delivered / AMGR_WIN_SAMPLES;	/* windows complete */
	uint32_t w;

	if (ms < 0) {
		return 0;
	}
	w = (uint32_t)ms / AMGR_WIN_MS;
	if (w >= done || done - w > AMGR_LEVELS) {
		return 0;	/* not played yet, or too long ago */
	}
	return m->level[w % AMGR_LEVELS];
}

enum amgr_reason amgr_finish(struct amgr *m, int stream_err)
{
	enum amgr_reason r = stream_err == -ECANCELED ? AMGR_STOPPED
			     : m->overflow		  ? AMGR_OVERFLOW
			     : (stream_err || m->timed_out) ? AMGR_ERROR
							  : AMGR_DONE;

	m->state = AMGR_IDLE;
	return r;
}
