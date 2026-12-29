/*
 * Minimal WebSocket client (RFC 6455), plain C shared with the PC harness.
 * Zephyr's own client pulls in its HTTP client and mbedTLS, which do not fit
 * the 960 KB image next to the network stack; the talk link (net_talk.c)
 * needs only this: the opening handshake, masked frames out, unmasked frames
 * in (text, binary, ping, pong, close), no extensions, no fragmentation out.
 * No socket code here: the caller moves the bytes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_WS_H
#define DMIS31_ROBOT_WS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum ws_op { WS_CONT = 0, WS_TEXT = 1, WS_BINARY = 2, WS_CLOSE = 8, WS_PING = 9, WS_PONG = 10 };

/* Opening request for ws://host:port/path with the 16 random bytes nonce.
 * accept gets the Sec-WebSocket-Accept value the server must send back
 * (29 bytes with its NUL). Returns the request length, or -1 if n is small.
 */
int ws_request(char *out, size_t n, const char *host, int port, const char *path,
	       const uint8_t nonce[16], char accept[29]);

/* Checks the server's answer (everything up to and including the empty
 * line). 0 when it is "101" with the expected accept value, -1 otherwise.
 */
int ws_response_ok(const char *resp, size_t n, const char *accept);
/* Length of the header block in buf (up to the end of "\r\n\r\n"), or 0. */
size_t ws_header_end(const char *buf, size_t n);

/* Header of one final client frame of len bytes, masked with mask; the
 * payload must then be masked with ws_mask(). Returns the header size
 * (2..14).
 */
int ws_frame_header(uint8_t out[14], enum ws_op op, size_t len, const uint8_t mask[4]);
void ws_mask(uint8_t *data, size_t n, const uint8_t mask[4], size_t offset);

/* Server frames, fed in pieces as they arrive. A frame whose payload is
 * larger than the buffer is skipped (too_big counts it).
 */
struct ws_rx {
	uint8_t *buf;
	size_t cap;
	/* state */
	uint8_t hdr[14];
	size_t hdr_n, need_hdr;
	uint64_t len, got;
	uint8_t op;
	bool fin, masked, in_payload;
	uint8_t mask[4];
	uint32_t too_big, bad;
};

void ws_rx_init(struct ws_rx *r, uint8_t *buf, size_t cap);
/* Takes up to n bytes of data; returns how many it used. When a frame is
 * complete it stops there and sets *op and *len (payload in r->buf); else
 * *op is -1. A protocol error (reserved bits, masked server frame, control
 * frame over 125 bytes) sets *op to -2.
 */
size_t ws_rx_feed(struct ws_rx *r, const uint8_t *data, size_t n, int *op, size_t *len);

/* SHA-1 and base64, for the handshake (and the selftest). */
void ws_sha1(const void *data, size_t n, uint8_t out[20]);
int ws_base64(const uint8_t *in, size_t n, char *out, size_t cap);	/* length, -1 */

#endif
