/* Learning progress file, see progress.h. SPDX-License-Identifier: Apache-2.0 */
#include <string.h>

#include "progress.h"

uint32_t progress_crc32(const void *data, size_t n)
{
	const uint8_t *p = data;
	uint32_t c = 0xffffffffu;

	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++) {
			c = c >> 1 ^ (0xedb88320u & (0u - (c & 1)));
		}
	}
	return ~c;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++) {
		p[i] = (uint8_t)(v >> (8 * i));
	}
}

static uint32_t get32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

int progress_save(const struct lesson *l, const char *(*word)(int i), uint32_t *saves,
		  uint8_t *buf, size_t max)
{
	size_t off = 16;
	uint32_t n = 0;

	for (int i = 0; i < l->n_themes && i < LESSON_MAX_THEMES; i++) {
		if (!l->seen[i] && !l->correct[i]) {
			continue;
		}
		if (off + 20 + 4 > max) {
			return -1;
		}
		memset(&buf[off], 0, PROGRESS_WORD_MAX);
		strncpy((char *)&buf[off], word(i), PROGRESS_WORD_MAX - 1);
		buf[off + 16] = (uint8_t)l->seen[i];
		buf[off + 17] = (uint8_t)(l->seen[i] >> 8);
		buf[off + 18] = (uint8_t)l->correct[i];
		buf[off + 19] = (uint8_t)(l->correct[i] >> 8);
		off += 20;
		n++;
	}
	if (off + 4 > max) {
		return -1;
	}
	memcpy(buf, "RPG1", 4);
	put32(buf + 4, n);
	put32(buf + 8, l->stars);
	put32(buf + 12, *saves);
	(*saves)++;
	put32(buf + off, progress_crc32(buf, off));
	return (int)(off + 4);
}

int progress_load(struct lesson *l, int (*find)(const char *word), uint32_t *saves,
		  const uint8_t *buf, size_t len)
{
	if (len < 20 || memcmp(buf, "RPG1", 4)) {
		return -1;
	}
	uint32_t n = get32(buf + 4);

	if (n > LESSON_MAX_THEMES * 4 || len != 16 + n * 20 + 4) {
		return -1;
	}
	if (progress_crc32(buf, len - 4) != get32(buf + len - 4)) {
		return -2;
	}
	int restored = 0;

	l->stars = get32(buf + 8);
	*saves = get32(buf + 12) + 1;
	for (uint32_t k = 0; k < n; k++) {
		const uint8_t *e = buf + 16 + k * 20;
		char w[PROGRESS_WORD_MAX];

		memcpy(w, e, PROGRESS_WORD_MAX);
		w[PROGRESS_WORD_MAX - 1] = 0;
		int i = find(w);

		if (i < 0 || i >= l->n_themes || i >= LESSON_MAX_THEMES) {
			continue;
		}
		l->seen[i] = (uint16_t)(e[16] | e[17] << 8);
		l->correct[i] = (uint16_t)(e[18] | e[19] << 8);
		restored++;
	}
	return restored;
}
