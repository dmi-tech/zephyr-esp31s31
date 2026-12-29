/*
 * Talk link messages, see talk.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "talk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool talk_id_ok(const char *s)
{
	size_t n = 0;

	if (!s) {
		return false;
	}
	for (; s[n]; n++) {
		char c = s[n];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		      c == '_' || c == '-')) {
			return false;
		}
	}
	return n > 0 && n < TALK_ID_MAX;
}

static int done(int r, size_t n)
{
	return r < 0 || (size_t)r >= n ? -1 : r;
}

int talk_hello(char *out, size_t n, const char *device_id)
{
	if (!talk_id_ok(device_id)) {
		return -1;
	}
	return done(snprintf(out, n, "{\"type\":\"hello\",\"version\":%d,\"device_id\":\"%s\"}",
			     TALK_VERSION, device_id),
		    n);
}

int talk_ready(char *out, size_t n, const char *session)
{
	if (!talk_id_ok(session)) {
		return -1;
	}
	return done(snprintf(out, n, "{\"type\":\"ready\",\"version\":%d,\"session_id\":\"%s\"}",
			     TALK_VERSION, session),
		    n);
}

int talk_audio_start(char *out, size_t n, const char *session, uint32_t turn)
{
	if (!talk_id_ok(session)) {
		return -1;
	}
	return done(snprintf(out, n,
			     "{\"type\":\"audio_start\",\"session_id\":\"%s\",\"turn_id\":%lu,"
			     "\"format\":\"pcm_s16le\",\"rate\":%d,\"channels\":1,\"frame_ms\":%d}",
			     session, (unsigned long)turn, TALK_RATE, TALK_FRAME_MS),
		    n);
}

int talk_audio_end(char *out, size_t n, const char *session, uint32_t turn, uint32_t frames,
		   uint32_t dropped, const char *reason)
{
	if (!talk_id_ok(session) || !talk_id_ok(reason)) {
		return -1;
	}
	return done(snprintf(out, n,
			     "{\"type\":\"audio_end\",\"session_id\":\"%s\",\"turn_id\":%lu,"
			     "\"frames\":%lu,\"dropped\":%lu,\"reason\":\"%s\"}",
			     session, (unsigned long)turn, (unsigned long)frames,
			     (unsigned long)dropped, reason),
		    n);
}

int talk_ack(char *out, size_t n, const char *session, uint32_t turn, uint32_t seq)
{
	if (!talk_id_ok(session)) {
		return -1;
	}
	return done(snprintf(out, n,
			     "{\"type\":\"ack\",\"session_id\":\"%s\",\"turn_id\":%lu,"
			     "\"seq\":%lu}",
			     session, (unsigned long)turn, (unsigned long)seq),
		    n);
}

int talk_turn_end(char *out, size_t n, const char *session, uint32_t turn, uint32_t played_ms,
		  uint32_t late, const char *reason)
{
	if (!talk_id_ok(session) || !talk_id_ok(reason)) {
		return -1;
	}
	return done(snprintf(out, n,
			     "{\"type\":\"turn_end\",\"session_id\":\"%s\",\"turn_id\":%lu,"
			     "\"played_ms\":%lu,\"late_blocks\":%lu,\"reason\":\"%s\"}",
			     session, (unsigned long)turn, (unsigned long)played_ms,
			     (unsigned long)late, reason),
		    n);
}

static size_t skip_ws(const char *s, size_t i, size_t n)
{
	while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
		i++;
	}
	return i;
}

/* Index of the value of "key" at the top level, or n. */
static size_t find_value(const char *s, size_t n, const char *key)
{
	size_t kl = strlen(key);
	int depth = 0;

	for (size_t i = 0; i < n; i++) {
		char c = s[i];

		if (c == '{' || c == '[') {
			depth++;
		} else if (c == '}' || c == ']') {
			depth--;
		} else if (c == '"') {
			size_t start = i + 1, e = start;

			while (e < n && s[e] != '"') {
				e += s[e] == '\\' ? 2 : 1;
			}
			if (e >= n) {
				return n;
			}
			size_t after = skip_ws(s, e + 1, n);
			bool is_key = after < n && s[after] == ':';

			if (is_key && depth == 1 && e - start == kl && memcmp(s + start, key, kl) == 0) {
				return skip_ws(s, after + 1, n);
			}
			i = e;
		}
	}
	return n;
}

int talk_json_str(const char *json, size_t n, const char *key, char *out, size_t cap)
{
	size_t v = find_value(json, n, key);

	if (v >= n || json[v] != '"') {
		return -1;
	}
	size_t k = 0;

	for (size_t i = v + 1; i < n; i++) {
		char c = json[i];

		if (c == '"') {
			out[k] = '\0';
			return 0;
		}
		if (k + 1 >= cap) {
			return -1;
		}
		if (c == '\\') {
			if (++i >= n) {
				return -1;
			}
			switch (json[i]) {
			case '"': case '\\': case '/':
				c = json[i];
				break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'u': {
				unsigned int u = 0;

				for (int d = 0; d < 4; d++) {
					char h = ++i < n ? json[i] : 0;

					u <<= 4;
					if (h >= '0' && h <= '9') {
						u |= (unsigned int)(h - '0');
					} else if (h >= 'a' && h <= 'f') {
						u |= (unsigned int)(h - 'a' + 10);
					} else if (h >= 'A' && h <= 'F') {
						u |= (unsigned int)(h - 'A' + 10);
					} else {
						return -1;
					}
				}
				c = u < 0x80 ? (char)u : '?';
				break;
			}
			default:
				return -1;
			}
		} else if ((unsigned char)c >= 0x80) {
			/* UTF-8 beyond ASCII: one '?' per character */
			while (i + 1 < n && ((unsigned char)json[i + 1] & 0xc0) == 0x80) {
				i++;
			}
			c = '?';
		}
		out[k++] = c;
	}
	return -1;
}

int talk_json_int(const char *json, size_t n, const char *key, long *val)
{
	size_t v = find_value(json, n, key);
	char tmp[24];
	size_t k = 0;

	if (v >= n) {
		return -1;
	}
	while (v < n && k + 1 < sizeof(tmp) && (json[v] == '-' || (json[v] >= '0' && json[v] <= '9'))) {
		tmp[k++] = json[v++];
	}
	if (k == 0 || (k == 1 && tmp[0] == '-')) {
		return -1;
	}
	tmp[k] = '\0';
	*val = strtol(tmp, NULL, 10);
	return 0;
}

int talk_parse_server(const char *s, char *host, size_t cap, int *port)
{
	const char *colon = strrchr(s, ':');
	size_t hl = colon ? (size_t)(colon - s) : strlen(s);

	if (hl == 0 || hl >= cap) {
		return -1;
	}
	for (size_t i = 0; i < hl; i++) {
		char c = s[i];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		      c == '.' || c == '-')) {
			return -1;
		}
	}
	memcpy(host, s, hl);
	host[hl] = '\0';
	*port = TALK_PORT;
	if (colon) {
		char *end;
		long p = strtol(colon + 1, &end, 10);

		if (*end || p < 1 || p > 65535) {
			return -1;
		}
		*port = (int)p;
	}
	return 0;
}

/* ------------------------------------------------------------ emotions */
const char *const talk_emotion_names[TALK_EMOTIONS] = {
	"idle", "happy", "sad", "excited", "surprise", "thinking", "listen", "speaking",
	"sleeping", "confused", "love", "laughing", "cheer", "party", "connect", "offline"
};

/* Other names for the same faces: the spelling of Architecture.xlsx (sections
 * 7-8: "surprised", "neutral").
 */
static const struct {
	const char *alias, *name;
} emotion_aliases[] = {
	{"surprised", "surprise"},
	{"neutral", "idle"},
};

int talk_emotion_id(const char *name)
{
	for (size_t a = 0; a < sizeof(emotion_aliases) / sizeof(emotion_aliases[0]); a++) {
		if (strcmp(name, emotion_aliases[a].alias) == 0) {
			name = emotion_aliases[a].name;
			break;
		}
	}
	for (int i = 0; i < TALK_EMOTIONS; i++) {
		if (strcmp(name, talk_emotion_names[i]) == 0) {
			return i;
		}
	}
	return -1;
}

int talk_parse_thinking(const char *json, size_t n, const char *session, long *turn)
{
	char type[16], sid[TALK_ID_MAX];

	if (talk_json_str(json, n, "type", type, sizeof(type)) != 0 || strcmp(type, "thinking") ||
	    talk_json_str(json, n, "session_id", sid, sizeof(sid)) != 0 || strcmp(sid, session) ||
	    talk_json_int(json, n, "turn_id", turn) != 0 || *turn < 1) {
		return -1;
	}
	return 0;
}

/* One event object: emotion, start_ms, intensity, optional transition_ms
 * (0 when missing); false when malformed.
 */
static bool parse_event(const char *e, size_t n, int *emo, long *start, long *level, long *tr)
{
	char name[16];

	if (talk_json_str(e, n, "emotion", name, sizeof(name)) != 0 ||
	    talk_json_int(e, n, "start_ms", start) != 0 ||
	    talk_json_int(e, n, "intensity", level) != 0) {
		return false;
	}
	if (talk_json_int(e, n, "transition_ms", tr) != 0) {
		*tr = 0;
	}
	*emo = talk_emotion_id(name);
	return *emo >= 0 && *start >= 0 && *start < TALK_TIMELINE_MS && *level >= 0 &&
	       *level <= 100 && *tr >= 0 && *tr <= TALK_TRANSITION_MS;
}

/* End (exclusive) of the object or array starting at s[i], or n. */
static size_t match_close(const char *s, size_t i, size_t n)
{
	int depth = 0;

	for (; i < n; i++) {
		if (s[i] == '"') {
			for (i++; i < n && s[i] != '"'; i += s[i] == '\\' ? 2 : 1) {
			}
		} else if (s[i] == '{' || s[i] == '[') {
			depth++;
		} else if ((s[i] == '}' || s[i] == ']') && --depth == 0) {
			return i + 1;
		}
	}
	return n;
}

int talk_parse_timeline(const char *json, size_t n, const char *session, long turn,
			struct talk_timeline *t)
{
	char type[24], sid[TALK_ID_MAX];
	long v, tid, seq;
	struct talk_timeline out = {0};

	if (talk_json_str(json, n, "type", type, sizeof(type)) != 0 ||
	    talk_json_str(json, n, "session_id", sid, sizeof(sid)) != 0 || strcmp(sid, session) ||
	    talk_json_int(json, n, "turn_id", &tid) != 0 || tid != turn ||
	    talk_json_int(json, n, "version", &v) != 0 || v != TALK_VERSION ||
	    talk_json_int(json, n, "seq", &seq) != 0 || seq != 1) {
		return -1;
	}
	if (strcmp(type, "emotion") == 0) {
		int emo;
		long start, level, dur, tr;

		if (!parse_event(json, n, &emo, &start, &level, &tr) ||
		    talk_json_int(json, n, "duration_ms", &dur) != 0 || dur < 1 || dur > 60000 ||
		    tr > dur) {
			return -1;
		}
		out.count = 1;
		out.emotion[0] = (uint8_t)emo;
		out.intensity[0] = (uint8_t)level;
		out.start_ms[0] = (int32_t)start;
		out.transition_ms[0] = (uint16_t)tr;
		out.duration_ms = (int32_t)dur;
		*t = out;
		return 0;
	}
	if (strcmp(type, "emotion_timeline") != 0) {
		return -1;
	}
	/* "events" at the top level: find it with a lookup that fails on arrays */
	const char *k = NULL;

	for (size_t i = 0; i + 8 < n; i++) {
		if (memcmp(json + i, "\"events\"", 8) == 0) {
			k = json + i + 8;
			break;
		}
	}
	if (!k) {
		return -1;
	}
	size_t i = (size_t)(k - json);

	while (i < n && json[i] != '[') {
		if (json[i] != ':' && json[i] != ' ' && json[i] != '\t' && json[i] != '\n' &&
		    json[i] != '\r') {
			return -1;
		}
		i++;
	}
	size_t end = match_close(json, i, n);

	if (i >= n || end >= n) {
		return -1;
	}
	for (i++; i < end - 1;) {
		if (json[i] == '{') {
			size_t e = match_close(json, i, end);
			int emo;
			long start, level, tr;

			if (e > end - 1 || out.count == TALK_EVENTS_MAX ||
			    !parse_event(json + i, e - i, &emo, &start, &level, &tr) ||
			    (out.count && start <= out.start_ms[out.count - 1])) {
				return -1;
			}
			out.emotion[out.count] = (uint8_t)emo;
			out.intensity[out.count] = (uint8_t)level;
			out.start_ms[out.count] = (int32_t)start;
			out.transition_ms[out.count] = (uint16_t)tr;
			out.count++;
			i = e;
		} else if (json[i] == ',' || json[i] == ' ' || json[i] == '\n' || json[i] == '\r' ||
			   json[i] == '\t') {
			i++;
		} else {
			return -1;
		}
	}
	if (!out.count) {
		return -1;
	}
	*t = out;
	return 0;
}

int talk_event_at(const struct talk_timeline *t, int32_t ms)
{
	for (int i = t->count; i > 0; i--) {
		int32_t elapsed = ms - t->start_ms[i - 1];

		if (elapsed >= 0) {
			return t->duration_ms && elapsed >= t->duration_ms ? -1 : i - 1;
		}
	}
	return -1;
}

int talk_emotion_at(const struct talk_timeline *t, int32_t ms)
{
	int i = talk_event_at(t, ms);

	return i < 0 ? 0 : t->emotion[i];
}
