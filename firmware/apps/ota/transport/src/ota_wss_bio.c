/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_bio.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <mbedtls/ssl.h>
#include <zephyr/kernel.h>
#include <zephyr/net/websocket.h>

#define MESSAGE_LIMIT 16384U
#define SEND_CHUNK    1024U
#define CONTROL_LIMIT 125U
#define CONTROL_BURST 8U

_Static_assert(SEND_CHUNK <= (size_t)INT_MAX, "send chunk must fit websocket result");
_Static_assert(sizeof(((struct otafleet_ota_wss_bio){0}).pending) <= (size_t)INT_MAX,
	       "pending frame must fit mbedTLS callback result");

int otafleet_ota_wss_bio_init(struct otafleet_ota_wss_bio *bio, int websocket_fd,
			      int32_t timeout_ms)
{
	if (bio == NULL || websocket_fd < 0 || timeout_ms <= 0) {
		return -EINVAL;
	}
	int64_t started_ms = k_uptime_get();
	if (started_ms > INT64_MAX - (int64_t)timeout_ms) {
		return -EOVERFLOW;
	}
	memset(bio, 0, sizeof(*bio));
	bio->fd = websocket_fd;
	bio->deadline_ms = started_ms + (int64_t)timeout_ms;
	return 0;
}

static int fail(struct otafleet_ota_wss_bio *bio)
{
	bio->failure = MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	return bio->failure;
}

static int timeout(struct otafleet_ota_wss_bio *bio)
{
	int64_t left = bio->deadline_ms - k_uptime_get();
	if (left <= 0) {
		bio->failure = MBEDTLS_ERR_SSL_TIMEOUT;
		return bio->failure;
	}
	/* The positive wait is capped at 1000 ms, which fits int. */
	return (int)(left > 1000 ? 1000 : left);
}

int otafleet_ota_wss_send(void *context, const unsigned char *data, size_t length)
{
	struct otafleet_ota_wss_bio *bio = context;
	if (bio == NULL || data == NULL) {
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (bio->failure != 0) {
		return bio->failure;
	}
	if (bio->closed) {
		return fail(bio);
	}
	if (length == 0) {
		return 0;
	}
	int wait_ms = timeout(bio);
	if (wait_ms < 0) {
		return wait_ms;
	}
	size_t chunk = length > SEND_CHUNK ? SEND_CHUNK : length;
	int ret = websocket_send_msg(bio->fd, data, chunk, WEBSOCKET_OPCODE_DATA_BINARY, true, true,
				     wait_ms);
	/* A timeout may follow a partial frame write. Retrying it could corrupt
	 * framing: invalidate this session instead of blindly returning WANT_WRITE.
	 */
	/* chunk is at most SEND_CHUNK, statically bounded below INT_MAX. */
	if (ret != (int)chunk) {
		return fail(bio);
	}
	return ret;
}

static int receive_frame(struct otafleet_ota_wss_bio *bio, int wait_ms)
{
	uint32_t flags = 0;
	uint64_t remaining = 0;
	int n = websocket_recv_msg(bio->fd, bio->pending, sizeof(bio->pending), &flags, &remaining,
				   wait_ms);
	if (n == -EAGAIN || n == -EINTR) {
		return MBEDTLS_ERR_SSL_WANT_READ;
	}
	if (n == -ENOTCONN) {
		bio->closed = true;
		return 0;
	}
	if (n < 0 || (size_t)n > sizeof(bio->pending)) {
		return fail(bio);
	}

	/* The pinned Zephyr flag is the positive constant 0x00000001. Cast it
	 * before complement so masking stays in the unsigned 32-bit domain.
	 */
	uint32_t kind = flags & ~(uint32_t)WEBSOCKET_FLAG_FINAL;
	if (kind == WEBSOCKET_FLAG_PING || kind == WEBSOCKET_FLAG_PONG ||
	    kind == WEBSOCKET_FLAG_CLOSE) {
		if (bio->frame_remaining != 0 || !(flags & WEBSOCKET_FLAG_FINAL) ||
		    remaining != 0 || (unsigned int)n > CONTROL_LIMIT) {
			return fail(bio);
		}
		if (kind == WEBSOCKET_FLAG_CLOSE) {
			bio->closed = true;
			return 0;
		}
		if (kind == WEBSOCKET_FLAG_PING &&
		    websocket_send_msg(bio->fd, bio->pending, (size_t)n, WEBSOCKET_OPCODE_PONG,
				       true, true, wait_ms) != n) {
			return fail(bio);
		}
		return 0;
	}
	if (bio->frame_remaining != 0) {
		if (flags != bio->frame_flags || remaining > bio->frame_remaining ||
		    (uint64_t)n != bio->frame_remaining - remaining) {
			return fail(bio);
		}
	} else {
		if ((kind == WEBSOCKET_FLAG_BINARY && bio->fragmented) ||
		    (kind == 0 && !bio->fragmented) ||
		    (kind != 0 && kind != WEBSOCKET_FLAG_BINARY)) {
			return fail(bio);
		}
		if (remaining > MESSAGE_LIMIT || (size_t)n > MESSAGE_LIMIT - remaining ||
		    bio->message_bytes > MESSAGE_LIMIT - remaining - (size_t)n) {
			return fail(bio);
		}
		bio->message_bytes += (size_t)n + (size_t)remaining;
		bio->frame_flags = flags;
	}
	bio->frame_remaining = remaining;
	if (remaining == 0) {
		bio->fragmented = !(flags & WEBSOCKET_FLAG_FINAL);
		if (!bio->fragmented) {
			bio->message_bytes = 0;
		}
	}
	bio->used = (size_t)n;
	bio->offset = 0;
	return n;
}

int otafleet_ota_wss_recv(void *context, unsigned char *data, size_t length)
{
	struct otafleet_ota_wss_bio *bio = context;
	if (bio == NULL || data == NULL) {
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (bio->failure != 0) {
		return bio->failure;
	}
	if (length == 0 || bio->closed) {
		return 0;
	}
	for (unsigned int i = 0; i < CONTROL_BURST; i++) {
		int wait_ms = timeout(bio);
		if (wait_ms < 0) {
			return wait_ms;
		}
		if (bio->offset < bio->used) {
			size_t n = bio->used - bio->offset;
			if (n > length) {
				n = length;
			}
			memcpy(data, bio->pending + bio->offset, n);
			bio->offset += n;
			/* n is bounded by the fixed-size pending buffer below INT_MAX. */
			return (int)n;
		}
		int ret = receive_frame(bio, wait_ms);
		if (ret < 0) {
			return ret;
		}
		if (bio->closed) {
			return 0;
		}
	}
	/* Bound ping/empty-frame processing; preserve pending data for next call. */
	return MBEDTLS_ERR_SSL_WANT_READ;
}
