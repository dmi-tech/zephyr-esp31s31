/*
 * PC harness for the robot's story engine and Lesson Manager.
 *
 *   robot_host selftest
 *   robot_host gen <model.bin> [-w word,word|all] [-n seeds] [-s first_seed]
 *                  [-k top_k] [-t temperature] [-m max_words]
 *   robot_host gfx <dir>           every screen at 480x272 and 160x80 as PPM,
 *                                  plus a story page with the reading mark
 *   robot_host say <words.vpk> "<text>" <out.wav>
 *                                  the robot's offline voice (TTS by joining
 *                                  recorded words) as a WAV, with word times
 *   robot_host talk <ip>[:port] [ms | in.wav] [reply.wav]   reply: needs --reply on the server
 *                                  the robot's talk link (src/ws.c, src/talk.c)
 *                                  against scripts/robot_talk_server.py: one
 *                                  turn of a 440 Hz tone, paced at 20 ms
 *   robot_host vision synth [n]    card reader on n synthetic frames
 *   robot_host vision <f.pgm>...   card reader on grey photos; the expected
 *                                  payload is the name before "__" with
 *                                  "_" for ":" (gen_robot_cards.py testset)
 *
 * "gen" writes one JSON object per story to stdout. It runs the same
 * src/story.c and the same upstream runtime (llm.h, int8 staged, int8
 * activations) as the board, so statistics measured here carry over.
 * scripts/robot_story_eval.py turns the output into the R-M02/R-M03/R-M05
 * numbers of the plan.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LLM_INT8_ACT 1
#include "llm.h"
#include "vocab.h"

#include "prompts.h"
#include "screens.h"
#include "selftest.h"
#include "story.h"
#include "talk.h"
#include "tts.h"
#include "vision.h"
#include "ws.h"

#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static Model model;
static Scratch scr;

static void *xmalloc(size_t n)
{
	void *p = aligned_alloc(16, (n + 15) & ~(size_t)15);

	if (!p) {
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
	return p;
}

static void load_model(const char *path)
{
	FILE *f = fopen(path, "rb");

	if (!f) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	uint8_t *buf = xmalloc((size_t)n);

	fseek(f, 0, SEEK_SET);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
		fprintf(stderr, "short read\n");
		exit(1);
	}
	fclose(f);
	if (llm_load(buf, &model) != 0 || model.out_vocab != VOCAB_N) {
		fprintf(stderr, "bad model or vocab mismatch\n");
		exit(1);
	}
	llm_stage_core_int8_alloc(&model, xmalloc);
	llm_stage_int8(&model.out_head, xmalloc(llm_stage_int8_bytes(&model.out_head)));

	const Cfg *c = &model.c;
	int D = c->dim, L = c->n_layers, P = c->ple_dim, F = c->ffn, S = c->seq_len;

	scr.x = xmalloc(D * 4);
	scr.h = xmalloc((F > D ? F : D) * 4);
	scr.qkv = xmalloc(3 * D * 4);
	scr.att = xmalloc(D * 4);
	scr.g1 = xmalloc(F * 4);
	scr.g2 = xmalloc((P > F ? P : F) * 4);
	scr.ple = xmalloc(L * P * 4);
	scr.tmpP = xmalloc(L * P * 4);
	scr.trow = xmalloc(L * P * 4);
	scr.scores = xmalloc(S * 4);
	scr.logits = xmalloc((size_t)model.out_vocab * 4);
	scr.kcache = xmalloc((size_t)L * S * D * 4);
	scr.vcache = xmalloc((size_t)L * S * D * 4);
}

static const float *host_forward(void *ctx, int token, int pos)
{
	(void)ctx;
	llm_forward(&model, token, pos, &scr);
	return scr.logits;
}

/* ------------------------------------------------------------- output */
static void json_str(const char *s, int n)
{
	putchar('"');
	for (int i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];

		if (c == '"' || c == '\\') {
			printf("\\%c", c);
		} else if (c < 0x20) {
			printf("\\u%04x", c);
		} else {
			putchar(c);
		}
	}
	putchar('"');
}

static int n_sent;

static void on_sentence(void *ctx, const char *s, int len, int index)
{
	(void)ctx;
	(void)index;
	if (n_sent++) {
		putchar(',');
	}
	json_str(s, len);
}

static void print_line(const char *l)
{
	puts(l);
}

static int find_theme(const char *w)
{
	for (int i = 0; i < THEME_N; i++) {
		if (!strcmp(THEMES[i].word, w)) {
			return i;
		}
	}
	return -1;
}

static int cmd_gen(int argc, char **argv)
{
	const char *words = "all";
	int seeds = 10;
	struct story_params p = STORY_PARAMS_DEFAULT;
	static struct story st;
	static uint32_t mask[(VOCAB_N + 31) / 32];

	p.seed = 1;
	for (int i = 3; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "-w")) {
			words = argv[i + 1];
		} else if (!strcmp(argv[i], "-n")) {
			seeds = atoi(argv[i + 1]);
		} else if (!strcmp(argv[i], "-s")) {
			p.seed = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		} else if (!strcmp(argv[i], "-k")) {
			p.top_k = atoi(argv[i + 1]);
		} else if (!strcmp(argv[i], "-t")) {
			p.temperature = (float)atof(argv[i + 1]);
		} else if (!strcmp(argv[i], "-b")) {
			p.theme_bias = (float)atof(argv[i + 1]);
		} else if (!strcmp(argv[i], "-g")) {
			p.theme_gap = atoi(argv[i + 1]);
		} else if (!strcmp(argv[i], "-m")) {
			p.max_words = atoi(argv[i + 1]);
		} else {
			fprintf(stderr, "unknown option %s\n", argv[i]);
			return 2;
		}
	}
	load_model(argv[2]);

	struct story_model m = {.forward = host_forward, .vocab_n = VOCAB_N,
				.seq_len = model.c.seq_len, .eos = 0, .vocab_blob = VOCAB_BLOB,
				.vocab_off = VOCAB_OFF};
	struct story_sink sink = {.on_sentence = on_sentence};
	int masked = story_init(&st, &m, mask);

	fprintf(stderr, "model seq=%d, %d tokens masked\n", model.c.seq_len, masked);

	int list[THEME_N], n = 0;

	if (!strcmp(words, "all")) {
		for (int i = 0; i < THEME_N; i++) {
			list[n++] = i;
		}
	} else {
		char buf[1024];

		snprintf(buf, sizeof(buf), "%s", words);
		for (char *w = strtok(buf, ","); w; w = strtok(NULL, ",")) {
			int t = find_theme(w);

			if (t < 0) {
				fprintf(stderr, "unknown theme %s\n", w);
				return 2;
			}
			list[n++] = t;
		}
	}
	uint32_t seed0 = p.seed;

	for (int i = 0; i < n; i++) {
		const struct theme *th = &THEMES[list[i]];

		for (int s = 0; s < seeds; s++) {
			struct story_result r;

			p.seed = seed0 + (uint32_t)s;
			printf("{\"word\":\"%s\",\"category\":\"%s\",\"seed\":%u,\"top_k\":%d,"
			       "\"temperature\":%.2f,\"bias\":%.2f,\"sentences\":[",
			       th->word, THEME_CATEGORY[th->category], p.seed, p.top_k, p.temperature,
			       p.theme_bias);
			n_sent = 0;
			story_run(&st, &p, &THEME_IDS[th->first], th->n, th->word, &sink, &r);
			printf("],\"end\":\"%s\",\"tokens\":%d,\"steps\":%d,\"words\":%d,\"theme_hits\":%d,"
			       "\"rewinds\":%d,\"hash\":\"%08x\"}\n",
			       story_end_name(r.end), r.tokens, r.steps, r.words, r.theme_hits,
			       r.rewinds, r.hash);
			fflush(stdout);
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ gfx */
struct ppm {
	int w, h;
	uint8_t *rgb;
};

static void ppm_flush(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
	struct ppm *p = ctx;

	for (int j = 0; j < h; j++) {
		for (int i = 0; i < w; i++) {
			uint16_t c = px[j * w + i];
			uint8_t *o = &p->rgb[((y + j) * p->w + x + i) * 3];

			o[0] = (uint8_t)((c >> 11) * 255 / 31);
			o[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
			o[2] = (uint8_t)((c & 31) * 255 / 31);
		}
	}
}

static int ppm_save(const struct ppm *p, const char *path)
{
	FILE *f = fopen(path, "wb");

	if (!f) {
		perror(path);
		return -1;
	}
	fprintf(f, "P6\n%d %d\n255\n", p->w, p->h);
	fwrite(p->rgb, 3, (size_t)(p->w * p->h), f);
	fclose(f);
	return 0;
}

static int cmd_gfx(const char *dir)
{
	static struct gfx_scene sc;
	static struct scr_state st;
	static uint16_t band[480 * 20];
	static uint8_t rgb[480 * 272 * 3];
	static const char *const names[SCR__N] = {"boot", "menu", "scan", "card",
						  "ask", "listen", "feedback", "story"};
	static const int sizes[2][2] = {{480, 272}, {160, 80}};
	char path[512];

	for (int z = 0; z < 2; z++) {
		int w = sizes[z][0], h = sizes[z][1];
		struct ppm p = {w, h, rgb};
		struct gfx_target t = {(int16_t)w, (int16_t)h, band, sizeof(band) / 2, false,
				       ppm_flush, &p};

		for (int k = 0; k < SCR__N; k++) {
			scr_init(&st, (enum scr_kind)k);
			snprintf(st.text, sizeof(st.text), k == SCR_BOOT ? "model ready" : "Great job!");
			snprintf(st.word, sizeof(st.word), k == SCR_CARD ? "purple" : "cat");
			snprintf(st.category, sizeof(st.category), k == SCR_CARD ? "color" : "animal");
			st.sel = 1;
			st.stars = 2;
			st.level = 60;
			if (k == SCR_STORY) {
				st.text[0] = 0;
				scr_story_sentence(&st, "Once upon a time, there was a little cat named "
							"Tom.", w, h, NULL);
				int b = scr_story_sentence(&st, "Tom liked to play in the garden with "
								"his red ball.", w, h, NULL);
				scr_story_mark(&st, b + 4, w, h);
			}
			scr_build(&sc, &st, w, h);
			gfx_render(&t, &sc, (struct gfx_rect){0, 0, (int16_t)w, (int16_t)h});
			snprintf(path, sizeof(path), "%s/%s_%dx%d.ppm", dir, names[k], w, h);
			if (ppm_save(&p, path) < 0) {
				return 1;
			}
			printf("%s ops=%u%s\n", path, sc.n, sc.overflow ? " OVERFLOW" : "");
		}
		/* card screens for a number and an object */
		static const char *const extra[][2] = {{"five", "number"}, {"butterfly", "animal"}};

		for (int e = 0; e < 2; e++) {
			scr_init(&st, SCR_CARD);
			snprintf(st.word, sizeof(st.word), "%s", extra[e][0]);
			snprintf(st.category, sizeof(st.category), "%s", extra[e][1]);
			scr_build(&sc, &st, w, h);
			gfx_render(&t, &sc, (struct gfx_rect){0, 0, (int16_t)w, (int16_t)h});
			snprintf(path, sizeof(path), "%s/card_%s_%dx%d.ppm", dir, extra[e][0], w, h);
			ppm_save(&p, path);
			printf("%s\n", path);
		}
	}
	return 0;
}

/* --------------------------------------------------------------- vision */
static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int read_pgm(const char *path, uint8_t *dst, int w, int h)
{
	FILE *f = fopen(path, "rb");
	int fw, fh, maxv;

	if (!f) {
		perror(path);
		return -1;
	}
	if (fscanf(f, "P5 %d %d %d", &fw, &fh, &maxv) != 3 || fw != w || fh != h || maxv != 255) {
		fprintf(stderr, "%s: need a %dx%d 8-bit PGM\n", path, w, h);
		fclose(f);
		return -1;
	}
	fgetc(f);
	size_t n = fread(dst, 1, (size_t)(w * h), f);

	fclose(f);
	return n == (size_t)(w * h) ? 0 : -1;
}

static int cmd_vision(int argc, char **argv)
{
	if (!strcmp(argv[2], "synth")) {
		int n = argc > 3 ? atoi(argv[3]) : 512, ok, wrong, missed, fp;
		double t0 = now_s();

		if (selftest_vision_frames(n, &ok, &wrong, &missed, &fp) < 0) {
			return 1;
		}
		int cards = n - n / 8;

		printf("[INFO] VISION synth %d frames (%d with a card): read %d (%.1f %%), wrong %d, "
		       "missed %d, false %d, %.2f ms/frame on this PC\n",
		       n, cards, ok, 100.0 * ok / cards, wrong, missed, fp, (now_s() - t0) * 1e3 / n);
		return wrong || fp ? 1 : 0;
	}
	static struct vision v;
	struct vision_card c[4];
	int ok = 0, wrong = 0, missed = 0, total = 0;
	double t_dec = 0;

	if (vision_init(&v, 320, 240, find_theme) < 0) {
		return 1;
	}
	for (int i = 2; i < argc; i++) {
		const char *base = strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i];
		char want[VISION_TEXT_MAX];
		const char *sep = strstr(base, "__");
		int n = sep ? (int)(sep - base) : (int)strlen(base);

		snprintf(want, sizeof(want), "%.*s", n, base);
		for (char *p = want; *p; p++) {
			if (*p == '_') {
				*p = ':';
				break;
			}
		}
		if (read_pgm(argv[i], vision_image(&v), 320, 240) < 0) {
			return 1;
		}
		double t0 = now_s();
		int got = vision_decode(&v, c, 4);

		t_dec += now_s() - t0;
		total++;
		if (got == 0) {
			missed++;
			printf("missed %s\n", base);
		} else if (!strcmp(c[0].text, want)) {
			ok++;
		} else {
			wrong++;
			printf("wrong %s -> %s\n", base, c[0].text);
		}
	}
	printf("[INFO] VISION %d photos: read %d (%.1f %%), wrong %d, missed %d, %.2f ms/frame "
	       "on this PC (grids %d, decode errors %d)\n",
	       total, ok, total ? 100.0 * ok / total : 0, wrong, missed,
	       total ? t_dec * 1e3 / total : 0, v.st.grids, v.st.errors);
	vision_free(&v);
	return wrong ? 1 : 0;
}

/* ------------------------------------------------------------------ say */
static FILE *pack_file;

static int file_read(void *ctx, uint32_t off, void *buf, uint32_t n)
{
	(void)ctx;
	if (fseek(pack_file, (long)off, SEEK_SET) != 0) {
		return -1;
	}
	return (int)fread(buf, 1, n, pack_file);
}

static void say_word(void *ctx, int word, uint32_t sample)
{
	(void)ctx;
	printf("  word %2d at %6.3f s\n", word, sample / (double)AUDIO_RATE);
}

static int cmd_say(const char *pack_path, const char *text, const char *out)
{
	static struct vpk pack;
	static struct tts t;
	struct vpk_io io = {NULL, file_read};
	int16_t buf[512];
	uint8_t h[44];

	pack_file = fopen(pack_path, "rb");
	if (!pack_file || vpk_open(&pack, &io) != 0) {
		fprintf(stderr, "%s: not a voice pack\n", pack_path);
		return 1;
	}
	FILE *f = fopen(out, "wb");

	if (!f) {
		perror(out);
		return 1;
	}
	fwrite(h, 1, 44, f);	/* header written at the end */
	tts_begin(&t, &pack, text, say_word, NULL);
	int n;

	while ((n = tts_read(&t, buf, 512)) > 0) {
		fwrite(buf, 2, (size_t)n, f);
	}
	wav_header_pcm16(h, AUDIO_RATE, t.st.samples);
	fseek(f, 0, SEEK_SET);
	fwrite(h, 1, 44, f);
	fclose(f);
	printf("[INFO] SAY %d words, %d spoken, %d missing, %.2f s (estimate %.2f s) -> %s\n",
	       t.st.words, t.st.spoken, t.st.missing, t.st.samples / (double)AUDIO_RATE,
	       tts_length_ms(&pack, text) / 1000.0, out);
	vpk_close(&pack);
	fclose(pack_file);
	return 0;
}

/* ------------------------------------------------------------ talk */
static int talk_fd = -1;
static uint8_t talk_rx_buf[4096];
static struct ws_rx talk_rx;

static void rand_bytes(uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		b[i] = (uint8_t)rand();
	}
}

static int talk_send(enum ws_op op, const void *data, size_t n)
{
	uint8_t buf[14 + TALK_FRAME_BYTES], mask[4];

	rand_bytes(mask, 4);
	int h = ws_frame_header(buf, op, n, mask);

	memcpy(buf + h, data, n);
	ws_mask(buf + h, n, mask, 0);
	return send(talk_fd, buf, (size_t)h + n, 0) == (ssize_t)(h + n) ? 0 : -1;
}

/* Next text or binary frame within ms into out (text: 0-terminated); answers
 * pings. Its opcode, or -1.
 */
static int talk_recv(char *out, size_t cap, size_t *n, int ms)
{
	static uint8_t b[4096];
	static size_t have, at;

	for (;;) {
		while (at < have) {
			int op;
			size_t len;

			at += ws_rx_feed(&talk_rx, b + at, have - at, &op, &len);
			if (op == WS_PING) {
				talk_send(WS_PONG, talk_rx_buf, len);
			} else if ((op == WS_TEXT || op == WS_BINARY) && len < cap) {
				memcpy(out, talk_rx_buf, len);
				out[len] = '\0';
				*n = len;
				return op;
			} else if (op == -2 || op == WS_CLOSE) {
				return -1;
			}
		}
		struct pollfd p = {.fd = talk_fd, .events = POLLIN};

		if (poll(&p, 1, ms) <= 0) {
			return -1;
		}
		ssize_t r = recv(talk_fd, b, sizeof(b), 0);

		if (r <= 0) {
			return -1;
		}
		have = (size_t)r;
		at = 0;
	}
}

static int talk_recv_text(char *out, size_t cap, int ms)
{
	size_t n;
	int op;

	while ((op = talk_recv(out, cap, &n, ms)) == WS_BINARY) {
	}
	return op == WS_TEXT ? 0 : -1;
}

/* After a turn: the server's reply (turn_start, PCM, turn_end) into a WAV, and
 * the robot's turn_end back. Prints when the reply came and how it was paced.
 */
static int talk_reply(const char *path, double t_end, const char *sid)
{
	char m[4096], text[200] = "";
	size_t n;
	long turn = -1;
	FILE *f = fopen(path, "wb");
	uint8_t hdr[44] = {0};
	uint32_t bytes = 0, frames = 0;
	double first = 0, last = 0, worst_ahead = 0;

	if (!f) {
		perror(path);
		return 1;
	}
	fwrite(hdr, 1, sizeof(hdr), f);
	for (;;) {
		int op = talk_recv(m, sizeof(m), &n, 30000);
		double t = now_s();

		if (op < 0) {
			printf("[FAIL] TALK reply: no turn_end\n");
			fclose(f);
			return 1;
		}
		if (op == WS_BINARY) {
			if (!frames) {
				first = t;
			}
			/* how far the audio ran ahead of real time (prebuffer: 0.2 s) */
			double ahead = (bytes / 32000.0) - (t - first);

			worst_ahead = ahead > worst_ahead ? ahead : worst_ahead;
			fwrite(m, 1, n, f);
			bytes += (uint32_t)n;
			frames++;
			last = t;
			continue;
		}
		char type[24];

		if (talk_json_str(m, n, "type", type, sizeof(type)) != 0) {
			continue;
		}
		if (!strcmp(type, "emotion_timeline") || !strcmp(type, "emotion")) {
			struct talk_timeline tl;
			int ok = talk_parse_timeline(m, n, sid, turn, &tl) == 0;
			int len = talk_ack(m, sizeof(m), sid, (uint32_t)turn, 1);

			printf("[INFO] TALK timeline %s, %d events, first %s\n", ok ? "ok" : "BAD",
			       ok ? tl.count : 0, ok ? talk_emotion_names[tl.emotion[0]] : "-");
			if (!ok) {
				fclose(f);
				return 1;
			}
			talk_send(WS_TEXT, m, (size_t)len);
		} else if (!strcmp(type, "turn_start")) {
			talk_json_int(m, n, "turn_id", &turn);
			talk_json_str(m, n, "text", text, sizeof(text));
			printf("[INFO] TALK reply turn %ld after %.2f s: \"%s\"\n", turn, t - t_end, text);
		} else if (!strcmp(type, "turn_end")) {
			break;
		}
	}
	uint32_t rate = TALK_RATE, br = TALK_RATE * 2, sz = 36 + bytes, ff = 16;
	uint16_t one = 1, two = 2, bits = 16;

	memcpy(hdr, "RIFF", 4);
	memcpy(hdr + 4, &sz, 4);
	memcpy(hdr + 8, "WAVEfmt ", 8);
	memcpy(hdr + 16, &ff, 4);
	memcpy(hdr + 20, &one, 2);
	memcpy(hdr + 22, &one, 2);
	memcpy(hdr + 24, &rate, 4);
	memcpy(hdr + 28, &br, 4);
	memcpy(hdr + 32, &two, 2);
	memcpy(hdr + 34, &bits, 2);
	memcpy(hdr + 36, "data", 4);
	memcpy(hdr + 40, &bytes, 4);
	fseek(f, 0, SEEK_SET);
	fwrite(hdr, 1, sizeof(hdr), f);
	fclose(f);
	uint32_t ms = bytes / 32;
	int len = talk_turn_end(m, sizeof(m), sid, (uint32_t)turn, ms, 0, "done");

	talk_send(WS_TEXT, m, (size_t)len);
	bool ok = turn == 1 && frames > 0 && worst_ahead < 0.5;

	printf("%s TALK reply %u ms in %u frames over %.2f s, at most %.2f s ahead of real time "
	       "-> %s\n", ok ? "[PASS]" : "[FAIL]", ms, frames, last - first, worst_ahead, path);
	return ok ? 0 : 1;
}

/* in.wav: 16 kHz mono 16-bit, its samples (header skipped); NULL: none */
static int16_t *read_wav16(const char *path, int *samples)
{
	FILE *f = fopen(path, "rb");
	uint8_t h[44];

	if (!f || fread(h, 1, 44, f) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
		if (f) {
			fclose(f);
		}
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long n = (ftell(f) - 44) / 2;
	int16_t *x = malloc((size_t)n * 2 + TALK_FRAME_BYTES);

	fseek(f, 44, SEEK_SET);
	*samples = x ? (int)fread(x, 2, (size_t)n, f) : 0;
	fclose(f);
	return x;
}

static int cmd_talk(const char *server, const char *what, const char *reply)
{
	int ms = 2000, have = 0;
	int16_t *wav = NULL;

	if (what && strstr(what, ".wav")) {
		wav = read_wav16(what, &have);
		if (!wav) {
			fprintf(stderr, "cannot read %s (16 kHz mono 16-bit WAV)\n", what);
			return 2;
		}
		ms = have / (TALK_RATE / 1000);
	} else if (what) {
		ms = atoi(what);
	}
	char host[40], req[256], acc[29], resp[512], m[256], sid[TALK_ID_MAX];
	uint8_t nonce[16];
	int port;
	size_t got = 0, he = 0;

	srand((unsigned)time(NULL));
	if (talk_parse_server(server, host, sizeof(host), &port) != 0) {
		fprintf(stderr, "bad address %s\n", server);
		return 2;
	}
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
	int one = 1;

	talk_fd = socket(AF_INET, SOCK_STREAM, 0);
	setsockopt(talk_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	if (inet_pton(AF_INET, host, &a.sin_addr) != 1 ||
	    connect(talk_fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
		perror("connect");
		return 1;
	}
	rand_bytes(nonce, 16);
	int n = ws_request(req, sizeof(req), host, port, TALK_PATH, nonce, acc);

	send(talk_fd, req, (size_t)n, 0);
	while (he == 0 && got < sizeof(resp) - 1) {
		ssize_t r = recv(talk_fd, resp + got, sizeof(resp) - 1 - got, 0);

		if (r <= 0) {
			break;
		}
		got += (size_t)r;
		he = ws_header_end(resp, got);
	}
	if (he == 0 || ws_response_ok(resp, he, acc) != 0) {
		printf("[FAIL] TALK handshake refused\n");
		return 1;
	}
	ws_rx_init(&talk_rx, talk_rx_buf, sizeof(talk_rx_buf));
	talk_send(WS_TEXT, m, (size_t)talk_hello(m, sizeof(m), "dmis31-host"));
	if (talk_recv_text(m, sizeof(m), 5000) ||
	    talk_json_str(m, strlen(m), "session_id", sid, sizeof(sid)) || !talk_id_ok(sid)) {
		printf("[FAIL] TALK no welcome\n");
		return 1;
	}
	talk_send(WS_TEXT, m, (size_t)talk_ready(m, sizeof(m), sid));
	talk_send(WS_TEXT, m, (size_t)talk_audio_start(m, sizeof(m), sid, 1));
	int frames = ms / TALK_FRAME_MS;
	struct timespec t0;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < frames; i++) {
		int16_t pcm[TALK_FRAME_SAMPLES];

		for (int k = 0; k < TALK_FRAME_SAMPLES; k++) {
			int at = i * TALK_FRAME_SAMPLES + k;

			pcm[k] = wav ? (at < have ? wav[at] : 0)
				     : (int16_t)(8000 * sin(2 * 3.14159265358979 * 440 * at / TALK_RATE));
		}
		talk_send(WS_BINARY, pcm, sizeof(pcm));
		struct timespec next = t0;
		long ns = t0.tv_nsec + (long)(i + 1) * TALK_FRAME_MS * 1000000L;

		next.tv_sec += ns / 1000000000L;
		next.tv_nsec = ns % 1000000000L;
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
	}
	talk_send(WS_TEXT, m, (size_t)talk_audio_end(m, sizeof(m), sid, 1, (uint32_t)frames, 0,
						     "release"));
	long t = 0, f = 0;
	double t_end = now_s();
	int ok = talk_recv_text(m, sizeof(m), 5000) == 0 &&
		 talk_json_int(m, strlen(m), "turn_id", &t) == 0 && t == 1 &&
		 talk_json_int(m, strlen(m), "frames", &f) == 0 && f == frames;

	printf("%s TALK session %s: %d frames sent, server acked %ld\n", ok ? "[PASS]" : "[FAIL]",
	       sid, frames, f);
	if (ok && reply) {
		ok = talk_reply(reply, t_end, sid) == 0;
		struct timespec w = {0, 100000000L};	/* let the server log our turn_end */

		nanosleep(&w, NULL);
	}
	talk_send(WS_CLOSE, "\x03\xe8", 2);
	close(talk_fd);
	free(wav);
	return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "talk")) {
		return cmd_talk(argv[2], argc >= 4 ? argv[3] : NULL, argc >= 5 ? argv[4] : NULL);
	}
	if (argc >= 5 && !strcmp(argv[1], "say")) {
		return cmd_say(argv[2], argv[3], argv[4]);
	}
	if (argc >= 3 && !strcmp(argv[1], "gfx")) {
		return cmd_gfx(argv[2]);
	}
	if (argc >= 3 && !strcmp(argv[1], "vision")) {
		return cmd_vision(argc, argv);
	}
	if (argc >= 2 && !strcmp(argv[1], "selftest")) {
		int f = selftest_run(print_line);

		printf("%s selftest %d failure(s)\n", f ? "[FAIL]" : "[PASS]", f);
		return f ? 1 : 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "gen")) {
		return cmd_gen(argc, argv);
	}
	fprintf(stderr, "usage: robot_host selftest | gen <model.bin> [-w words] [-n seeds] "
			"[-s seed] [-k top_k] [-t temp] [-b theme_bias] [-g theme_gap] [-m max_words]\n"
			"       robot_host gfx <dir> | vision synth [n] | vision <f.pgm>...\n"
			"       robot_host say <words.vpk> <text> <out.wav>\n"
			"       robot_host talk <ip>[:port] [ms | in.wav] [reply.wav]\n");
	return 2;
}
