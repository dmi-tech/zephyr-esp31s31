/*
 * Minimal WebSocket client, see ws.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ws.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------- SHA-1 */
static uint32_t rol(uint32_t x, int n)
{
	return (x << n) | (x >> (32 - n));
}

static void sha1_block(uint32_t h[5], const uint8_t *p)
{
	uint32_t w[80];

	for (int i = 0; i < 16; i++) {
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
		       (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	}
	for (int i = 16; i < 80; i++) {
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];

	for (int i = 0; i < 80; i++) {
		uint32_t f, k;

		if (i < 20) {
			f = (b & c) | (~b & d);
			k = 0x5a827999;
		} else if (i < 40) {
			f = b ^ c ^ d;
			k = 0x6ed9eba1;
		} else if (i < 60) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8f1bbcdc;
		} else {
			f = b ^ c ^ d;
			k = 0xca62c1d6;
		}
		uint32_t t = rol(a, 5) + f + e + k + w[i];

		e = d;
		d = c;
		c = rol(b, 30);
		b = a;
		a = t;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}

void ws_sha1(const void *data, size_t n, uint8_t out[20])
{
	uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
	const uint8_t *p = data;
	uint8_t last[128] = {0};
	size_t full = n / 64 * 64, rest = n - full;
	uint64_t bits = (uint64_t)n * 8;

	for (size_t i = 0; i < full; i += 64) {
		sha1_block(h, p + i);
	}
	memcpy(last, p + full, rest);
	last[rest] = 0x80;
	size_t tail = rest < 56 ? 64 : 128;

	for (int i = 0; i < 8; i++) {
		last[tail - 1 - i] = (uint8_t)(bits >> (8 * i));
	}
	sha1_block(h, last);
	if (tail == 128) {
		sha1_block(h, last + 64);
	}
	for (int i = 0; i < 20; i++) {
		out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
	}
}

int ws_base64(const uint8_t *in, size_t n, char *out, size_t cap)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t len = (n + 2) / 3 * 4;

	if (cap < len + 1) {
		return -1;
	}
	for (size_t i = 0, o = 0; i < n; i += 3, o += 4) {
		uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) |
			     (i + 2 < n ? in[i + 2] : 0);

		out[o] = t[v >> 18];
		out[o + 1] = t[(v >> 12) & 63];
		out[o + 2] = i + 1 < n ? t[(v >> 6) & 63] : '=';
		out[o + 3] = i + 2 < n ? t[v & 63] : '=';
	}
	out[len] = '\0';
	return (int)len;
}

/* --------------------------------------------------------- handshake */
static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

int ws_request(char *out, size_t n, const char *host, int port, const char *path,
	       const uint8_t nonce[16], char accept[29])
{
	char key[25], cat[24 + sizeof(GUID)];
	uint8_t sha[20];

	ws_base64(nonce, 16, key, sizeof(key));
	snprintf(cat, sizeof(cat), "%s%s", key, GUID);
	ws_sha1(cat, strlen(cat), sha);
	ws_base64(sha, 20, accept, 29);
	int r = snprintf(out, n,
			 "GET %s HTTP/1.1\r\n"
			 "Host: %s:%d\r\n"
			 "Upgrade: websocket\r\n"
			 "Connection: Upgrade\r\n"
			 "Sec-WebSocket-Key: %s\r\n"
			 "Sec-WebSocket-Version: 13\r\n\r\n",
			 path, host, port, key);

	return r < 0 || (size_t)r >= n ? -1 : r;
}

size_t ws_header_end(const char *buf, size_t n)
{
	for (size_t i = 3; i < n; i++) {
		if (buf[i - 3] == '\r' && buf[i - 2] == '\n' && buf[i - 1] == '\r' &&
		    buf[i] == '\n') {
			return i + 1;
		}
	}
	return 0;
}

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* Value of header name (case-insensitive) in the block, or NULL. */
static const char *header(const char *s, size_t n, const char *name, size_t *vlen)
{
	size_t nl = strlen(name);

	for (size_t i = 0; i + nl + 1 < n; i++) {
		if (i > 0 && s[i - 1] != '\n') {
			continue;
		}
		size_t k = 0;

		while (k < nl && lower(s[i + k]) == lower(name[k])) {
			k++;
		}
		if (k < nl || s[i + nl] != ':') {
			continue;
		}
		size_t v = i + nl + 1;

		while (v < n && s[v] == ' ') {
			v++;
		}
		size_t e = v;

		while (e < n && s[e] != '\r' && s[e] != '\n') {
			e++;
		}
		while (e > v && s[e - 1] == ' ') {
			e--;
		}
		*vlen = e - v;
		return s + v;
	}
	return NULL;
}

int ws_response_ok(const char *resp, size_t n, const char *accept)
{
	size_t vl;
	const char *v;

	if (n < 12 || memcmp(resp, "HTTP/1.1 101", 12) != 0) {
		return -1;
	}
	v = header(resp, n, "Sec-WebSocket-Accept", &vl);
	return v && vl == strlen(accept) && memcmp(v, accept, vl) == 0 ? 0 : -1;
}

/* ------------------------------------------------------------ frames */
int ws_frame_header(uint8_t out[14], enum ws_op op, size_t len, const uint8_t mask[4])
{
	int h = 2;

	out[0] = (uint8_t)(0x80 | op);
	if (len < 126) {
		out[1] = (uint8_t)(0x80 | len);
	} else if (len < 65536) {
		out[1] = 0x80 | 126;
		out[2] = (uint8_t)(len >> 8);
		out[3] = (uint8_t)len;
		h = 4;
	} else {
		out[1] = 0x80 | 127;
		for (int i = 0; i < 8; i++) {
			out[2 + i] = (uint8_t)((uint64_t)len >> (56 - 8 * i));
		}
		h = 10;
	}
	memcpy(out + h, mask, 4);
	return h + 4;
}

void ws_mask(uint8_t *data, size_t n, const uint8_t mask[4], size_t offset)
{
	for (size_t i = 0; i < n; i++) {
		data[i] ^= mask[(offset + i) & 3];
	}
}

void ws_rx_init(struct ws_rx *r, uint8_t *buf, size_t cap)
{
	memset(r, 0, sizeof(*r));
	r->buf = buf;
	r->cap = cap;
	r->need_hdr = 2;
}

static void rx_reset(struct ws_rx *r)
{
	r->hdr_n = 0;
	r->need_hdr = 2;
	r->in_payload = false;
	r->got = 0;
}

size_t ws_rx_feed(struct ws_rx *r, const uint8_t *data, size_t n, int *op, size_t *len)
{
	size_t used = 0;

	*op = -1;
	*len = 0;
	while (used < n) {
		if (!r->in_payload) {
			r->hdr[r->hdr_n++] = data[used++];
			if (r->hdr_n == 2) {
				uint8_t l7 = r->hdr[1] & 0x7f;

				r->fin = r->hdr[0] & 0x80;
				r->op = r->hdr[0] & 0x0f;
				r->masked = r->hdr[1] & 0x80;
				r->need_hdr = 2 + (l7 == 126 ? 2 : l7 == 127 ? 8 : 0) +
					      (r->masked ? 4 : 0);
				if ((r->hdr[0] & 0x70) || r->masked ||
				    (r->op >= 8 && (l7 > 125 || !r->fin))) {
					r->bad++;
					rx_reset(r);
					*op = -2;
					return used;
				}
			}
			if (r->hdr_n < 2 || r->hdr_n < r->need_hdr) {
				continue;
			}
			uint8_t l7 = r->hdr[1] & 0x7f;

			r->len = l7;
			if (l7 == 126) {
				r->len = (uint64_t)r->hdr[2] << 8 | r->hdr[3];
			} else if (l7 == 127) {
				r->len = 0;
				for (int i = 0; i < 8; i++) {
					r->len = r->len << 8 | r->hdr[2 + i];
				}
			}
			r->in_payload = true;
			r->got = 0;
		} else {
			uint64_t want = r->len - r->got;
			size_t take = (size_t)(want < n - used ? want : n - used);

			if (r->len <= r->cap) {
				memcpy(r->buf + r->got, data + used, take);
			}
			r->got += take;
			used += take;
		}
		if (r->in_payload && r->got == r->len) {
			bool fits = r->len <= r->cap;

			if (!fits) {
				r->too_big++;
			}
			uint8_t o = r->op;
			size_t l = (size_t)r->len;

			rx_reset(r);
			if (fits) {
				*op = o;
				*len = l;
				return used;
			}
		}
	}
	return used;
}
