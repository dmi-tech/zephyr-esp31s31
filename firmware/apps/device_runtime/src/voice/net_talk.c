/*
 * Talk over Ethernet, see net_talk.h. Messages in talk.h, framing in ws.c.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "net_talk.h"
#include "emotion.h"
#include "audio_mgr.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/socket.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>

#include "hw.h"
#include "talk.h"
#include "ws.h"

void *robot_psram_malloc(size_t n);

#define SERVER_FILE "TALK.TXT"
#define QUEUE_DEPTH 64		/* x 20 ms = 1.28 s */
#define PING_MS 15000
#define PONG_MS 5000
#define IO_MS 5000		/* handshake and welcome */
#define POLL_MS 10
#define DL_DEPTH 500		/* reply frames: 10 s */
#define RX_CAP 4096		/* largest server message (SWE2: 4096) */

enum { IT_START, IT_AUDIO, IT_END, IT_PLAYED };
enum { DL_START, DL_AUDIO, DL_END, DL_TIMELINE };
/* One console line at a time: the face's "MIT talk: ..." (display loop) and
 * the talk threads print at the same moment, and printk lines from two
 * threads came out mixed ("MIT t[talk] turn 19: server thinking", R-PROTO01).
 */
static K_MUTEX_DEFINE(log_lock);

void net_talk_log(const char *fmt, ...)
{
	static char line[160];
	va_list ap;

	k_mutex_lock(&log_lock, K_FOREVER);
	va_start(ap, fmt);
	vsnprintk(line, sizeof(line), fmt, ap);
	va_end(ap);
	printk("%s", line);
	k_mutex_unlock(&log_lock);
}


BUILD_ASSERT(sizeof(struct talk_timeline) <= TALK_FRAME_BYTES);

struct item {
	uint8_t kind;
	uint8_t reason;		/* IT_END: index into REASON */
	uint16_t n;		/* bytes in data */
	uint32_t turn;
	uint32_t frames, dropped;	/* IT_END */
	uint8_t data[TALK_FRAME_BYTES];
};

static const char *const REASON[] = {"release", "limit", "error"};

/* reply frames from the net thread to the player */
struct dl_item {
	uint8_t kind;
	uint16_t n;
	uint32_t turn;
	uint8_t data[TALK_FRAME_BYTES];
};

static struct k_msgq dl_queue;
/* The face: talk, player and net threads feed the Emotion Manager (emotion.c),
 * the display loop reads it with net_talk_emotion().
 */
static struct emo_mgr emo = {.last = {.emotion = -1}};
static struct k_spinlock emo_lock;

#define EMO(call)                                                                          \
	do {                                                                               \
		k_spinlock_key_t key_ = k_spin_lock(&emo_lock);                            \
		call;                                                                      \
		k_spin_unlock(&emo_lock, key_);                                            \
	} while (0)
static atomic_t play_stop;
static atomic_t dl_overflow;

static struct k_msgq queue;
static bool queue_ok;
static K_SEM_DEFINE(press_sem, 0, 1);
static atomic_t stop_flag = ATOMIC_INIT(1);
static atomic_t busy;
static atomic_t mode;
static K_MUTEX_DEFINE(cfg_lock);
static char server_host[40];
static int server_port;
static atomic_t server_gen;	/* changes with every new address */

static struct {
	bool connected;
	char session[TALK_ID_MAX];
	char device[TALK_ID_MAX];
	uint32_t turns, frames_sent, dropped, lost_turns, acked_turn, acked_frames;
	uint32_t connects, failures;
	uint32_t replies, reply_frames, played_ms, late_blocks, dl_dropped;
	uint32_t timelines, bad_timelines;
	uint32_t thinking, thinking_ignored;	/* server "thinking" messages */
	char reply_text[96];
	int last_err;
	int64_t connected_at;
} st;

/* ------------------------------------------------------------ capture */
struct capture {
	uint32_t turn, frames, dropped;
};

static int sink(void *ctx, const int16_t *pcm, int n)
{
	struct capture *c = ctx;
	struct item it = {.kind = IT_AUDIO, .n = (uint16_t)(2 * n), .turn = c->turn};

	/* the wire format is little-endian, the CPU order */
	memcpy(it.data, pcm, it.n);
	if (k_msgq_put(&queue, &it, K_NO_WAIT) == 0) {
		c->frames++;
	} else {
		c->dropped++;
	}
	return 0;
}

static void talk_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_sem_take(&press_sem, K_FOREVER);
		if (!queue_ok) {
			continue;
		}
		atomic_set(&busy, 1);
		struct capture cap = {.turn = ++st.turns};
		struct item it = {.kind = IT_START, .turn = cap.turn};

		k_msgq_put(&queue, &it, K_MSEC(100));
		hw_leds(LED_LISTEN);
		EMO(emo_listen(&emo));
		int ms = hw_mic_stream(TALK_MAX_MS, sink, &cap, &stop_flag, NULL);

		EMO(emo_listen_end(&emo, ms > 0, k_uptime_get()));

		hw_leds(LED_IDLE);
		hw_led_level(0);
		st.dropped += cap.dropped;
		it = (struct item){.kind = IT_END, .turn = cap.turn, .frames = cap.frames,
				   .dropped = cap.dropped,
				   .reason = ms < 0 ? 2 : ms >= TALK_MAX_MS ? 1 : 0};
		if (k_msgq_put(&queue, &it, K_MSEC(200)) != 0) {
			/* the sender is stuck; it will see no end for this turn */
			st.lost_turns++;
		}
		net_talk_log("[talk] turn %u: %d ms, %u frames queued, %u dropped\n", cap.turn, ms,
		       cap.frames, cap.dropped);
		atomic_set(&busy, 0);
	}
}

K_THREAD_DEFINE(talk_tid, 3072, talk_thread, NULL, NULL, NULL, 4, 0, 0);

void net_talk_press(bool down)
{
	if (down) {
		if (atomic_get(&busy)) {
			return;
		}
		atomic_set(&play_stop, 1);	/* talking over a reply stops it */
		atomic_set(&stop_flag, 0);
		k_sem_give(&press_sem);
	} else {
		atomic_set(&stop_flag, 1);
	}
}

/* ------------------------------------------------------------ player */
/* The reply being played: the queue handling here, the decisions (when to
 * start, when to give up, what is heard, how loud, why it ended) in the
 * Audio Manager (audio_mgr.c), read by the display under emo_lock.
 */
static struct amgr amgr;
BUILD_ASSERT(AMGR_RATE == TALK_RATE && AMGR_FRAME_MS == TALK_FRAME_MS, "one audio format");

struct player {
	struct dl_item cur;
	int at;			/* bytes of cur used */
	bool have;
	bool started, tl_new;	/* told the Emotion Manager: reply started, timeline */
	struct talk_timeline tl;	/* count 0: none, "speaking" all along */
};

/* Next reply frame into p->cur; false when none is queued yet. */
static bool next_frame(struct player *p)
{
	struct dl_item it;

	while (!amgr.ended && k_msgq_get(&dl_queue, &it, K_NO_WAIT) == 0) {
		if (it.kind == DL_TIMELINE && it.turn == amgr.turn) {
			memcpy(&p->tl, it.data, sizeof(p->tl));
			p->tl_new = true;
			continue;
		}
		if (it.kind == DL_AUDIO && it.turn == amgr.turn) {
			p->cur = it;
			p->at = 0;
			p->have = true;
			amgr_data(&amgr, k_uptime_get());
			return true;
		}
		if (it.kind == DL_END || it.kind == DL_START) {
			amgr_end(&amgr);	/* a new start ends this reply too */
		}
	}
	amgr_timed_out(&amgr, k_uptime_get());
	return false;
}

static int play_src(void *ctx, int16_t *pcm, int n)
{
	struct player *p = ctx;

	if (!p->have && !next_frame(p)) {
		return amgr.ended ? 0 : -EAGAIN;
	}
	if (n == 0) {
		return 1;
	}
	int k = MIN(n, (p->cur.n - p->at) / 2);

	memcpy(pcm, p->cur.data + p->at, (size_t)k * 2);
	p->at += k * 2;

	k_spinlock_key_t key = k_spin_lock(&emo_lock);

	amgr_played(&amgr, pcm, k);
	if (!p->started) {	/* the first audio: the timeline before it is read */
		emo_reply_start(&emo);
		p->started = true;
	}
	if (p->tl_new) {
		emo_timeline(&emo, &p->tl);
		p->tl_new = false;
	}
	/* the face follows what is heard, not what has arrived */
	emo_heard(&emo, amgr_heard_ms(&amgr));
	k_spin_unlock(&emo_lock, key);
	if (p->at >= p->cur.n) {
		p->have = false;
	}
	return k;
}

static void player_thread(void *a, void *b, void *c)
{
	static struct player p;
	struct dl_item it;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	while (!queue_ok) {	/* net_talk_init() sets the queues up */
		k_msleep(100);
	}
	for (;;) {
		if (k_msgq_get(&dl_queue, &it, K_FOREVER) != 0 || it.kind != DL_START) {
			continue;	/* frames of a reply already given up */
		}
		p = (struct player){0};
		EMO(amgr_start(&amgr, it.turn, k_uptime_get()));
		atomic_set(&play_stop, 0);
		atomic_set(&dl_overflow, 0);
		/* a little ahead, so network jitter does not reach the speaker */
		while (!amgr_ready(&amgr, k_msgq_num_used_get(&dl_queue), k_uptime_get())) {
			k_msleep(10);
		}
		EMO(amgr_playing(&amgr));
		struct hw_say_stats ps;

		hw_leds(LED_SPEAK);
		int r = hw_spk_stream(play_src, &p, &play_stop, &ps, NULL);

		hw_leds(LED_IDLE);
		EMO(emo_reply_end(&emo));
		/* throw away what is left of this reply */
		while (!amgr.ended && k_msgq_peek(&dl_queue, &it) == 0 && it.kind != DL_START) {
			k_msgq_get(&dl_queue, &it, K_NO_WAIT);
			if (it.kind == DL_END) {
				amgr_end(&amgr);
			}
		}
		if (atomic_get(&dl_overflow)) {
			amgr_overflow(&amgr);
		}
		uint32_t ms = ps.samples / (TALK_RATE / 1000);
		enum amgr_reason reason;

		EMO(reason = amgr_finish(&amgr, r));

		st.replies++;
		st.played_ms += ms;
		st.late_blocks += ps.late_blocks;
		struct item done = {.kind = IT_PLAYED, .turn = amgr.turn, .frames = ms,
				    .dropped = ps.late_blocks, .reason = (uint8_t)reason};

		k_msgq_put(&queue, &done, K_MSEC(200));
		net_talk_log("[talk] reply %u: %u ms played, %u late blocks, %s (%d)\n", amgr.turn, ms,
		       ps.late_blocks, amgr_reason_names[reason], r);
		net_talk_log("[talk] reply %u: mouth levels %u %u %u %u (40 ms windows, closed..wide)\n",
			     amgr.turn, amgr.mouths[0], amgr.mouths[1], amgr.mouths[2],
			     amgr.mouths[3]);
	}
}

K_THREAD_DEFINE(player_tid, 3072, player_thread, NULL, NULL, NULL, 7, 0, 0);

/* ------------------------------------------------------------ network */
static int sock = -1;
static struct ws_rx rx;
static uint8_t *rx_buf;	/* RX_CAP bytes in PSRAM */
static int reply_turn = -1;	/* reply being received, -1: none */
static uint32_t rx_total, rx_frames;	/* since connect, for the protocol-error report */
static uint8_t rx_last[32];	/* the last bytes fed, same */
static uint8_t tx_buf[14 + TALK_FRAME_BYTES];
static int64_t last_rx_ms, ping_sent_ms;

static int send_all(const void *data, size_t n)
{
	const uint8_t *p = data;

	while (n > 0) {
		ssize_t r = zsock_send(sock, p, n, 0);

		if (r < 0) {
			return -errno;
		}
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static int send_frame(enum ws_op op, const void *data, size_t n)
{
	uint8_t mask[4];

	if (n > TALK_FRAME_BYTES) {
		return -EMSGSIZE;
	}
	sys_rand_get(mask, sizeof(mask));
	int h = ws_frame_header(tx_buf, op, n, mask);

	memcpy(tx_buf + h, data, n);
	ws_mask(tx_buf + h, n, mask, 0);
	return send_all(tx_buf, (size_t)h + n);
}

static int send_text(const char *s, int n)
{
	return n < 0 ? -EINVAL : send_frame(WS_TEXT, s, (size_t)n);
}

static void close_sock(void)
{
	if (sock >= 0) {
		zsock_close(sock);
		sock = -1;
	}
	st.connected = false;
}

/* Waits up to ms for data; returns bytes read into buf, 0 on timeout, < 0. */
static int recv_some(void *buf, size_t n, int ms)
{
	struct zsock_pollfd p = {.fd = sock, .events = ZSOCK_POLLIN};
	int r = zsock_poll(&p, 1, ms);

	if (r <= 0) {
		return r < 0 ? -errno : 0;
	}
	ssize_t got = zsock_recv(sock, buf, n, 0);

	return got > 0 ? (int)got : got == 0 ? -ECONNRESET : -errno;
}

/* One server frame. Returns 0, or < 0 to drop the connection. */
static int on_frame(int op, size_t len)
{
	char type[20];
	long v;

	last_rx_ms = k_uptime_get();
	switch (op) {
	case WS_PING:
		return send_frame(WS_PONG, rx_buf, MIN(len, 125));
	case WS_PONG:
		ping_sent_ms = 0;
		return 0;
	case WS_CLOSE:
		return -ECONNRESET;
	case WS_TEXT:
		if (talk_json_str((char *)rx_buf, len, "type", type, sizeof(type)) != 0) {
			return 0;
		}
		if (!strcmp(type, "welcome")) {
			char sid[TALK_ID_MAX];

			if (talk_json_str((char *)rx_buf, len, "session_id", sid, sizeof(sid)) ||
			    !talk_id_ok(sid)) {
				return -EPROTO;
			}
			strcpy(st.session, sid);
			char m[96];

			return send_text(m, talk_ready(m, sizeof(m), st.session));
		}
		/* everything after welcome belongs to this session */
		char sid[TALK_ID_MAX];

		if (strcmp(type, "error") &&
		    (talk_json_str((char *)rx_buf, len, "session_id", sid, sizeof(sid)) ||
		     strcmp(sid, st.session))) {
			net_talk_log("[talk] %s of another session ignored\n", type);
			return 0;
		}
		if (!strcmp(type, "audio_ack") &&
		    talk_json_int((char *)rx_buf, len, "turn_id", &v) == 0) {
			st.acked_turn = (uint32_t)v;
			if (talk_json_int((char *)rx_buf, len, "frames", &v) == 0) {
				st.acked_frames = (uint32_t)v;
			}
		} else if (!strcmp(type, "thinking")) {
			long t;
			bool taken = false;

			/* only for the turn just sent, not over a reply (nor while the
			 * child talks or the reply plays: the Emotion Manager decides)
			 */
			if (talk_parse_thinking((char *)rx_buf, len, st.session, &t) == 0 &&
			    t == (long)st.turns && reply_turn < 0) {
				EMO(taken = emo_think(&emo, k_uptime_get()));
			}
			if (taken) {
				st.thinking++;
				net_talk_log("[talk] turn %ld: server thinking\n", t);
			} else {
				st.thinking_ignored++;
				net_talk_log("[talk] server thinking ignored (turn %u, reply %d)\n", st.turns,
				       reply_turn);
			}
		} else if (!strcmp(type, "turn_start") &&
			   talk_json_int((char *)rx_buf, len, "turn_id", &v) == 0 && v > 0) {
			struct dl_item it = {.kind = DL_START, .turn = (uint32_t)v};

			reply_turn = (int)v;
			st.reply_text[0] = '\0';
			talk_json_str((char *)rx_buf, len, "text", st.reply_text,
				      sizeof(st.reply_text));
			k_msgq_put(&dl_queue, &it, K_MSEC(50));
			if (st.reply_text[0]) {
				net_talk_log("[talk] reply %ld: \"%s\"\n", v, st.reply_text);
			}
		} else if ((!strcmp(type, "emotion_timeline") || !strcmp(type, "emotion")) &&
			   reply_turn > 0) {
			static struct dl_item it;
			struct talk_timeline tl;
			char m[120];

			if (talk_parse_timeline((char *)rx_buf, len, st.session, reply_turn, &tl)) {
				st.bad_timelines++;
				net_talk_log("[talk] reply %d: bad %s, ignored\n", reply_turn, type);
				return 0;	/* no ack: the server sees it was refused */
			}
			it.kind = DL_TIMELINE;
			it.turn = (uint32_t)reply_turn;
			memcpy(it.data, &tl, sizeof(tl));
			k_msgq_put(&dl_queue, &it, K_MSEC(50));
			st.timelines++;
			return send_text(m, talk_ack(m, sizeof(m), st.session, (uint32_t)reply_turn, 1));
		} else if (!strcmp(type, "turn_end") && reply_turn >= 0 &&
			   talk_json_int((char *)rx_buf, len, "turn_id", &v) == 0 && v == reply_turn) {
			struct dl_item it = {.kind = DL_END, .turn = (uint32_t)reply_turn};

			k_msgq_put(&dl_queue, &it, K_MSEC(50));
			reply_turn = -1;
		} else if (!strcmp(type, "error")) {
			net_talk_log("[talk] server error: %.*s\n", (int)MIN(len, 120), (char *)rx_buf);
		}
		return 0;
	case WS_BINARY:
		if (reply_turn >= 0 && len >= 2 && len <= TALK_FRAME_BYTES) {
			static struct dl_item it;

			it.kind = DL_AUDIO;
			it.turn = (uint32_t)reply_turn;
			it.n = (uint16_t)(len & ~1u);
			memcpy(it.data, rx_buf, it.n);
			if (k_msgq_put(&dl_queue, &it, K_NO_WAIT) == 0) {
				st.reply_frames++;
			} else {
				st.dl_dropped++;
				atomic_set(&dl_overflow, 1);
			}
		}
		return 0;
	default:
		return 0;
	}
}

static int feed(const uint8_t *d, size_t n)
{
	while (n > 0) {
		int op;
		size_t len;
		size_t u = ws_rx_feed(&rx, d, n, &op, &len);

		for (size_t i = 0; i < u; i++) {
			rx_last[(rx_total + i) % sizeof(rx_last)] = d[i];
		}
		rx_total += (uint32_t)u;
		d += u;
		n -= u;
		if (op == -2) {
			/* where the stream went wrong: the header bytes, and what came before */
			printk("[talk] bad frame at byte %u after %u frames (reply %d), header %02x %02x, "
			       "last bytes:", rx_total, rx_frames, reply_turn, rx.hdr[0], rx.hdr[1]);
			for (size_t i = 0; i < sizeof(rx_last); i++) {
				printk(" %02x", rx_last[(rx_total + i) % sizeof(rx_last)]);
			}
			printk("\n");
			return -EPROTO;
		}
		if (op >= 0) {
			rx_frames++;
			int r = on_frame(op, len);

			if (r < 0) {
				return r;
			}
		}
	}
	return 0;
}

static int ws_open(const char *host, int port)
{
	struct net_sockaddr_in a = {.sin_family = NET_AF_INET, .sin_port = net_htons(port)};
	char req[256], acc[29];
	static char resp[512];
	uint8_t nonce[16];
	size_t got = 0, he = 0;
	int one = 1, r;

	if (zsock_inet_pton(NET_AF_INET, host, &a.sin_addr) != 1) {
		return -EINVAL;
	}
	sock = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
	if (sock < 0) {
		return -errno;
	}
	/* 640-byte frames every 20 ms: send each at once */
	zsock_setsockopt(sock, NET_IPPROTO_TCP, ZSOCK_TCP_NODELAY, &one, sizeof(one));
	if (zsock_connect(sock, (struct net_sockaddr *)&a, sizeof(a)) < 0) {
		return -errno;
	}
	sys_rand_get(nonce, sizeof(nonce));
	r = ws_request(req, sizeof(req), host, port, TALK_PATH, nonce, acc);
	r = r < 0 ? -EINVAL : send_all(req, (size_t)r);
	for (int64_t end = k_uptime_get() + IO_MS; r == 0 && he == 0;) {
		int left = (int)(end - k_uptime_get());

		r = left <= 0 ? -ETIMEDOUT : recv_some(resp + got, sizeof(resp) - 1 - got, left);
		if (r > 0) {
			got += (size_t)r;
			he = ws_header_end(resp, got);
			r = he == 0 && got >= sizeof(resp) - 1 ? -EMSGSIZE : 0;
		}
	}
	if (r == 0 && ws_response_ok(resp, he, acc) != 0) {
		resp[MIN(got, 40)] = '\0';
		net_talk_log("[talk] refused: %s\n", resp);
		r = -ECONNREFUSED;
	}
	if (r) {
		return r;
	}
	ws_rx_init(&rx, rx_buf, RX_CAP);
	reply_turn = -1;
	rx_total = rx_frames = 0;
	st.session[0] = '\0';
	r = feed((uint8_t *)resp + he, got - he);
	char m[96];

	r = r ? r : send_text(m, talk_hello(m, sizeof(m), st.device));
	/* wait for welcome (on_frame answers it with ready) */
	for (int64_t end = k_uptime_get() + IO_MS; r == 0 && !st.session[0];) {
		static uint8_t b[256];
		int left = (int)(end - k_uptime_get());

		r = left <= 0 ? -ETIMEDOUT : recv_some(b, sizeof(b), left);
		r = r > 0 ? feed(b, (size_t)r) : r;
	}
	return r;
}

static int send_item(const struct item *it)
{
	char m[200];

	switch (it->kind) {
	case IT_START:
		return send_text(m, talk_audio_start(m, sizeof(m), st.session, it->turn));
	case IT_AUDIO:
		st.frames_sent++;
		return send_frame(WS_BINARY, it->data, it->n);
	case IT_PLAYED:
		return send_text(m, talk_turn_end(m, sizeof(m), st.session, it->turn, it->frames,
						  it->dropped, amgr_reason_names[it->reason]));
	default:
		return send_text(m, talk_audio_end(m, sizeof(m), st.session, it->turn, it->frames,
						   it->dropped, REASON[it->reason]));
	}
}

static bool have_ipv4(void)
{
	struct net_if *iface = net_if_get_default();

	return iface && net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED) != NULL;
}

/* Queue items while there is no connection: thrown away, one turn lost per
 * start.
 */
static void drain(void)
{
	static struct item it;

	while (k_msgq_get(&queue, &it, K_NO_WAIT) == 0) {
		if (it.kind == IT_START) {
			st.lost_turns++;
		}
	}
}

static void net_thread(void *a, void *b, void *c)
{
	static struct item it;
	int backoff = 1;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		char host[sizeof(server_host)];
		int port;

		k_mutex_lock(&cfg_lock, K_FOREVER);
		strcpy(host, server_host);
		port = server_port;
		k_mutex_unlock(&cfg_lock);
		long gen = atomic_get(&server_gen);

		if (!host[0] || !have_ipv4() || !queue_ok) {
			if (queue_ok) {
				drain();
			}
			k_msleep(200);
			continue;
		}
		int r = ws_open(host, port);

		if (r) {
			st.failures++;
			st.last_err = r;
			close_sock();
			net_talk_log("[talk] %s:%d: error %d, again in %d s\n", host, port, r, backoff);
			for (int i = 0; i < backoff * 10 && atomic_get(&server_gen) == gen; i++) {
				drain();
				k_msleep(100);
			}
			backoff = MIN(backoff * 2, 30);
			continue;
		}
		backoff = 1;
		st.connected = true;
		st.connects++;
		st.connected_at = last_rx_ms = k_uptime_get();
		ping_sent_ms = 0;
		net_talk_log("[talk] connected to %s:%d, session %s\n", host, port, st.session);
		while (r == 0 && atomic_get(&server_gen) == gen) {
			uint8_t b[256];
			int64_t now = k_uptime_get();

			r = recv_some(b, sizeof(b), POLL_MS);
			r = r > 0 ? feed(b, (size_t)r) : r;
			while (r == 0 && k_msgq_get(&queue, &it, K_NO_WAIT) == 0) {
				r = send_item(&it);
			}
			if (r == 0 && ping_sent_ms == 0 && now - last_rx_ms >= PING_MS) {
				ping_sent_ms = now;
				r = send_frame(WS_PING, "", 0);
			} else if (r == 0 && ping_sent_ms && now - ping_sent_ms >= PONG_MS) {
				r = -ETIMEDOUT;
			}
		}
		st.last_err = r;
		close_sock();
		if (reply_turn >= 0) {	/* the rest of that reply will not come */
			struct dl_item it = {.kind = DL_END, .turn = (uint32_t)reply_turn};

			k_msgq_put(&dl_queue, &it, K_MSEC(50));
			reply_turn = -1;
		}
		net_talk_log("[talk] disconnected (%d)\n", r);
	}
}

K_THREAD_DEFINE(net_tid, 4096, net_thread, NULL, NULL, NULL, 10, 0, 0);

/* ------------------------------------------------------------ control */
static int apply_server(const char *s)
{
	char host[sizeof(server_host)];
	int port;

	if (talk_parse_server(s, host, sizeof(host), &port) != 0) {
		return -EINVAL;
	}
	k_mutex_lock(&cfg_lock, K_FOREVER);
	strcpy(server_host, host);
	server_port = port;
	k_mutex_unlock(&cfg_lock);
	atomic_inc(&server_gen);
	return 0;
}

int net_talk_set_server(const char *s)
{
	if (apply_server(s) != 0) {
		return -EINVAL;
	}
	atomic_set(&mode, 1);
	return hw_file_save(SERVER_FILE, s, strlen(s));
}

bool net_talk_mode(void)
{
	return atomic_get(&mode) != 0;
}

void net_talk_set_mode(bool on)
{
	atomic_set(&mode, on);
	if (!on) {
		net_talk_press(false);
	}
}

void net_talk_init(void)
{
	struct net_if *iface = net_if_get_default();
	void *buf = robot_psram_malloc(QUEUE_DEPTH * sizeof(struct item));
	void *dl = robot_psram_malloc(DL_DEPTH * sizeof(struct dl_item));
	char s[48] = {0};

	rx_buf = robot_psram_malloc(RX_CAP);
	if (dl) {
		k_msgq_init(&dl_queue, dl, sizeof(struct dl_item), DL_DEPTH);
	}
	if (buf && dl && rx_buf) {
		k_msgq_init(&queue, buf, sizeof(struct item), QUEUE_DEPTH);
		queue_ok = true;
	}
	if (iface) {
		const struct net_linkaddr *l = net_if_get_link_addr(iface);

		snprintf(st.device, sizeof(st.device), "dmis31-%02x%02x%02x",
			 l->len >= 6 ? l->addr[3] : 0, l->len >= 6 ? l->addr[4] : 0,
			 l->len >= 6 ? l->addr[5] : 0);
		net_dhcpv4_start(iface);
	}
	int n = hw_file_load(SERVER_FILE, s, sizeof(s) - 1, NULL);

	if (n > 0) {
		while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) {
			n--;
		}
		s[n] = '\0';
		if (apply_server(s) == 0) {
			atomic_set(&mode, 1);
		}
	}
}

void net_talk_status(void (*line)(const char *s))
{
	struct net_if *iface = net_if_get_default();
	struct net_in_addr *ip = iface ? net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED)
				       : NULL;
	char a[NET_IPV4_ADDR_LEN] = "-", b[200];

	if (ip) {
		net_addr_ntop(NET_AF_INET, ip, a, sizeof(a));
	}
	snprintf(b, sizeof(b), "[INFO] TALK device %s, link %s, IPv4 %s, mode %s", st.device,
		 iface && net_if_is_carrier_ok(iface) ? "up" : "down", a,
		 net_talk_mode() ? "on (button streams)" : "off (button to lesson)");
	line(b);
	k_mutex_lock(&cfg_lock, K_FOREVER);
	snprintf(b, sizeof(b), "[INFO] TALK server %s%s%.0d, %s%s, %u connects, %u failures, "
			       "last error %d",
		 server_host[0] ? server_host : "(none: talk server <ip>[:port])",
		 server_host[0] ? ":" : "", server_host[0] ? server_port : 0,
		 st.connected ? "connected, session " : "not connected",
		 st.connected ? st.session : "", st.connects, st.failures, st.last_err);
	k_mutex_unlock(&cfg_lock);
	line(b);
	snprintf(b, sizeof(b), "[INFO] TALK turns %u (%u lost), frames sent %u, dropped %u, "
			       "server acked turn %u (%u frames), queue %u/%d",
		 st.turns, st.lost_turns, st.frames_sent, st.dropped, st.acked_turn,
		 st.acked_frames, queue_ok ? k_msgq_num_used_get(&queue) : 0, QUEUE_DEPTH);
	line(b);
	snprintf(b, sizeof(b), "[INFO] TALK replies %u, frames %u (%u dropped), played %u ms, "
			       "%u late blocks, last text \"%s\"",
		 st.replies, st.reply_frames, st.dl_dropped, st.played_ms, st.late_blocks,
		 st.reply_text);
	line(b);
	int f = net_talk_face();

	snprintf(b, sizeof(b), "[INFO] TALK emotion timelines %u (%u refused), server thinking %u "
		 "(%u ignored), face %s", st.timelines, st.bad_timelines, st.thinking,
		 st.thinking_ignored, f >= 0 ? talk_emotion_names[f] : "-");
	line(b);
}

void net_talk_emotion(struct emo_view *v)
{
	bool wanted = net_talk_mode() && server_host[0];

	EMO(emo_link(&emo, wanted, st.connected); *v = emo_get(&emo, k_uptime_get()));
}

int net_talk_mouth(int32_t *heard_ms)
{
	int m = -1;
	int32_t heard = 0;

	EMO(if (amgr.state == AMGR_PLAYING) {
		heard = amgr_heard_ms(&amgr);
		m = (int)amgr_mouth_at(&amgr, heard);
	});
	if (heard_ms) {
		*heard_ms = heard;
	}
	return m;
}

int net_talk_face(void)
{
	struct emo_view v;

	net_talk_emotion(&v);
	return v.emotion;
}

static void out_line(const char *s)
{
	printk("%s\n", s);
}

static int cmd_talk(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(sh);
	if (argc >= 3 && !strcmp(argv[1], "server")) {
		int r = net_talk_set_server(argv[2]);

		if (r == -EINVAL) {
			printk("[FAIL] TALK address: numeric IPv4 with an optional :port\n");
			return 0;
		}
		printk("[INFO] TALK server %s%s\n", argv[2],
		       r ? " (not saved: no SD card)" : ", saved to /SD:/ROBOT/" SERVER_FILE);
	} else if (argc >= 2 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off"))) {
		net_talk_set_mode(argv[1][1] == 'n');
	} else if (argc >= 2 && !strcmp(argv[1], "send")) {
		/* as if the button were held for ms */
		int ms = argc >= 3 ? atoi(argv[2]) : 3000;

		net_talk_press(true);
		k_msleep(CLAMP(ms, 100, TALK_MAX_MS));
		net_talk_press(false);
		k_msleep(300);
	} else if (argc >= 2 && strcmp(argv[1], "status")) {
		printk("talk status | server <ip>[:port] | on | off | send [ms]\n");
		return 0;
	}
	net_talk_status(out_line);
	return 0;
}

SHELL_CMD_ARG_REGISTER(talk, NULL,
		       "Talk over Ethernet: talk status|server <ip>[:port]|on|off|send [ms]",
		       cmd_talk, 1, 2);
