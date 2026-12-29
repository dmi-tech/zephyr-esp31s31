/*
 * Story engine of the English robot: turns the language model's logits into a
 * child-safe story, one finished sentence at a time.
 *
 *  - top-k sampling with temperature and a seed (same seed, same story)
 *  - token mask: no non-ASCII or control tokens, no single-token banned word
 *  - banned words that span several tokens are caught when the word ends: the
 *    engine rewinds to the word's first token and samples again without it
 *    (the KV cache is positional, so rewinding costs one forward step)
 *  - sentences are handed out only when complete and checked, so a banned word
 *    can never reach the speaker or the screen
 *  - stops at the first sentence end after max_words, at end of text, at the
 *    token cap, or as soon as should_stop() returns true
 *
 * Portable C with no Zephyr dependency: the same file runs on the board and in
 * the PC harness (host/), which checks it over thousands of stories.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_STORY_H
#define DMIS31_ROBOT_STORY_H

#include <stdbool.h>
#include <stdint.h>

#define STORY_MAX_TOKENS 256	/* model context (seq_len) */
#define STORY_TEXT_MAX 2048
#define STORY_MAX_K 64
#define STORY_MAX_BANS 8	/* rewinds allowed at one position */
#define STORY_MAX_THEME_TOKENS 12	/* single tokens spelling the theme or its plural */

struct story_params {
	uint32_t seed;		/* 0 is mapped to a fixed non-zero seed */
	int top_k;		/* 1 = greedy */
	float temperature;
	int max_words;		/* stop at the first sentence end after this many words */
	int max_tokens;		/* hard cap, prompt included */
	float theme_bias;	/* added to the logits of the theme word's tokens; 0 = off */
	int theme_gap;		/* ...only while the theme is absent from the last theme_gap words */
};

#define STORY_PARAMS_DEFAULT                                                                       \
	{.seed = 1, .top_k = 30, .temperature = 0.8f, .max_words = 100, .max_tokens = STORY_MAX_TOKENS,  \
	 .theme_bias = 4.f, .theme_gap = 30}

struct story_model {
	void *ctx;
	/* Runs one decode step for token at position pos; returns the logits or NULL on an input error. */
	const float *(*forward)(void *ctx, int token, int pos);
	int vocab_n;		/* output vocabulary (logits per step) */
	int seq_len;
	int eos;
	const unsigned char *vocab_blob;	/* token id -> bytes */
	const unsigned int *vocab_off;		/* blob[off[id] .. off[id + 1]) */
};

struct story_sink {
	void *ctx;
	/* A finished sentence, ASCII, single spaces, no newline. index counts from 0. */
	void (*on_sentence)(void *ctx, const char *s, int len, int index);
	/* Polled before every decode step; may be NULL. */
	bool (*should_stop)(void *ctx);
};

enum story_end { STORY_END_EOS, STORY_END_LENGTH, STORY_END_CAP, STORY_END_STOP, STORY_END_FILTER };

struct story_result {
	enum story_end end;
	int tokens;		/* generated tokens kept, prompt excluded */
	int steps;		/* forward steps run, prompt and rewinds included */
	int words;		/* generated words in emitted sentences */
	int sentences;
	int theme_hits;		/* generated words equal to the theme (or its plural) */
	int rewinds;		/* banned multi-token words caught and resampled */
	uint32_t hash;		/* FNV-1a of the emitted text, for determinism checks */
};

struct story {
	const struct story_model *m;
	uint32_t *mask;		/* 1 bit per token: never sample */
	int masked;		/* tokens in the mask */
	uint16_t theme_tok[STORY_MAX_THEME_TOKENS];
	int n_theme_tok;
	/* working state of one run */
	uint16_t tok[STORY_MAX_TOKENS];
	uint16_t off[STORY_MAX_TOKENS + 1];	/* text offset before each token */
	char text[STORY_TEXT_MAX];
	char sent[STORY_TEXT_MAX];
};

/* mask must hold (vocab_n + 31) / 32 words. Returns the number of masked tokens. */
int story_init(struct story *st, const struct story_model *m, uint32_t *mask);

int story_run(struct story *st, const struct story_params *p, const uint16_t *prompt, int n_prompt,
	      const char *theme, const struct story_sink *sink, struct story_result *res);

bool story_word_banned(const char *w, int len);
const char *story_end_name(enum story_end e);

#endif
