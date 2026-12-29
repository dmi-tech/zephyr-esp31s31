/*
 * Offline speech (plan 2.5, R-S02/R-S03): a sentence read aloud by joining
 * recorded words from the voice pack on the SD card.
 *
 * Voice pack "words.vpk" (scripts/gen_robot_voice.py), little-endian:
 *   header  "VPK1", u32 count, u32 rate, u32 index offset (16)
 *   index   count x { char word[16] (lower case, NUL padded), u32 offset,
 *                     u32 samples }, sorted by word
 *   clip    i16 predictor, u8 step index, u8 0, then samples/2 bytes of
 *           IMA ADPCM (audio.h)
 * Names in the index, tried in this order (all but the plain one optional):
 *   "#1a2b3c4d"  a whole clause read in one go: FNV-1a of its words, lower
 *                case with single spaces ("show me the cat")
 *   "cat."       before a pause, at the end, or alone: the voice falls
 *   "cat"        inside a sentence
 * The index (24 bytes per word, ~72 KB for 3000 words) is kept in memory;
 * clips are streamed from the file.
 *
 * The reader splits text at spaces like the story page (screens.c), so word
 * i here is word i on the screen: on_word() tells at which sample word i
 * starts to sound, and the page moves its mark there. Punctuation becomes a pause;
 * words missing from the pack become a short gap and are counted.
 *
 * Plain C, shared with the PC harness.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_TTS_H
#define DMIS31_ROBOT_TTS_H

#include <stdbool.h>
#include <stdint.h>

#include "audio.h"

#define VPK_WORD_MAX 16

struct vpk_io {
	void *ctx;
	/* Reads n bytes at off; returns the number read, or < 0. */
	int (*read)(void *ctx, uint32_t off, void *buf, uint32_t n);
};

struct vpk_entry {
	char word[VPK_WORD_MAX];
	uint32_t off, samples;
};

struct vpk {
	struct vpk_io io;
	struct vpk_entry *index;	/* malloc'd */
	uint32_t count, rate;
};

/* Returns 0, -1 not a voice pack, -2 out of memory. */
int vpk_open(struct vpk *p, const struct vpk_io *io);
void vpk_close(struct vpk *p);
/* Entry of a lower-case word, or NULL. */
const struct vpk_entry *vpk_find(const struct vpk *p, const char *word);

#define TTS_TEXT_MAX 480
#define TTS_GAP_MS 10		/* between words: the clips are cut out of sentences */
#define TTS_COMMA_MS 200
#define TTS_STOP_MS 400		/* after . ! ? */
#define TTS_MISSING_MS 150	/* in place of a word the pack lacks */

struct tts_stats {
	int words, spoken, missing;
	uint32_t samples;
};

struct tts {
	const struct vpk *pack;	/* may be NULL: timing only, MISSING_MS per word */
	char text[TTS_TEXT_MAX];
	int pos;		/* next char of text */
	int word;		/* index of the next space-separated word */
	/* current clip */
	const struct vpk_entry *clip;
	uint32_t clip_left;	/* samples */
	uint32_t clip_off;	/* file offset of the next ADPCM byte */
	struct adpcm_state ad;
	int16_t carry;		/* second sample of a decoded byte */
	bool have_carry;
	uint32_t silence;	/* samples of silence still to emit */
	void (*on_word)(void *ctx, int word, uint32_t sample);
	void *ctx;
	struct tts_stats st;
	bool inside;		/* pos is inside a clause */
	bool done;
};

/* on_word(ctx, word, sample): word starts at that sample of the output
 * (counted from tts_begin); called from inside tts_read().
 */
void tts_begin(struct tts *t, const struct vpk *pack, const char *text,
	       void (*on_word)(void *ctx, int word, uint32_t sample), void *ctx);
/* Fills up to n samples; returns how many (0 = finished). */
int tts_read(struct tts *t, int16_t *out, int n);
/* Spoken length of text in ms (same rules, nothing decoded). */
bool tts_covers(const struct vpk *pack, const char *text);
uint32_t tts_length_ms(const struct vpk *pack, const char *text);
/* Lower-case lookup key of one space-separated token: letters, digits and
 * inner apostrophes. Returns the key length (0 = nothing to say); *pause_ms
 * gets the pause its punctuation asks for.
 */
int tts_key(const char *tok, int len, char *key, int *pause_ms);

#endif
