/* SPDX-License-Identifier: Apache-2.0 */
/* Emotion Manager: see emotion.h. */
#include "emotion.h"

#include <string.h>

void emo_init(struct emo_mgr *m)
{
	memset(m, 0, sizeof(*m));
	m->last.emotion = -1;
}

void emo_listen(struct emo_mgr *m)
{
	m->state = EMO_LISTEN;
	m->waiting = false;
}

void emo_listen_end(struct emo_mgr *m, bool got_audio, int64_t now_ms)
{
	if (m->state != EMO_LISTEN) {
		return;
	}
	m->state = got_audio ? EMO_THINK : EMO_IDLE;
	m->waiting = got_audio;
	m->think_since = now_ms;
}

bool emo_think(struct emo_mgr *m, int64_t now_ms)
{
	/* only while a reply is awaited: not while the child talks, nor over a reply */
	if (!m->waiting || (m->state != EMO_THINK && m->state != EMO_IDLE)) {
		return false;
	}
	m->state = EMO_THINK;
	m->think_since = now_ms;
	return true;
}

void emo_reply_start(struct emo_mgr *m)
{
	if (m->state == EMO_LISTEN) {
		return;		/* a reply the child is already talking over */
	}
	m->state = EMO_REPLY;
	m->tl.count = 0;
	m->heard_ms = 0;
	m->waiting = false;
}

void emo_timeline(struct emo_mgr *m, const struct talk_timeline *tl)
{
	if (m->state == EMO_REPLY) {
		m->tl = *tl;
	}
}

void emo_heard(struct emo_mgr *m, int32_t ms)
{
	if (m->state == EMO_REPLY) {
		m->heard_ms = ms < 0 ? 0 : ms;
	}
}

void emo_reply_end(struct emo_mgr *m)
{
	if (m->state != EMO_LISTEN) {
		m->state = EMO_IDLE;	/* also a reply that brought no audio */
		m->waiting = false;
	}
}

void emo_link(struct emo_mgr *m, bool wanted, bool up)
{
	m->link_wanted = wanted;
	m->link_up = up;
}

static struct emo_view view(struct emo_mgr *m, int64_t now_ms)
{
	struct emo_view v = {.emotion = -1, .intensity = EMO_INTENSITY};

	if (m->state == EMO_THINK && now_ms - m->think_since > EMO_THINK_MS) {
		m->state = EMO_IDLE;	/* no reply came; a later think() brings it back */
	}
	switch (m->state) {
	case EMO_LISTEN:
		v.emotion = talk_emotion_id("listen");
		break;
	case EMO_THINK:
		v.emotion = talk_emotion_id("thinking");
		break;
	case EMO_REPLY:
		if (!m->tl.count) {
			v.emotion = talk_emotion_id("speaking");
			break;
		}
		int i = talk_event_at(&m->tl, m->heard_ms);

		v.emotion = i < 0 ? 0 : m->tl.emotion[i];
		if (i >= 0) {
			v.intensity = m->tl.intensity[i];
			v.transition_ms = m->tl.transition_ms[i];
		}
		break;
	case EMO_IDLE:
		if (m->link_wanted && !m->link_up) {
			v.emotion = talk_emotion_id("offline");
		}
		break;
	}
	return v;
}

struct emo_view emo_get(struct emo_mgr *m, int64_t now_ms)
{
	struct emo_view v = view(m, now_ms);

	v.seq = m->last.seq + (v.emotion != m->last.emotion);
	m->last = v;
	return v;
}
