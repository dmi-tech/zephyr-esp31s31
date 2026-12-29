/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_upgrade.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psa/crypto.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/websocket.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/base64.h>

int otafleet_wss_upgrade_verified_tls(int socket_fd, const char *host,
				      struct otafleet_wss_upgrade_storage *storage,
				      int32_t timeout_ms)
{
	if (socket_fd < 0 || storage == NULL || timeout_ms <= 0 ||
	    otafleet_wss_validate_host(host) != 0) {
		return -EINVAL;
	}
	int64_t started_ms = k_uptime_get();
	if (started_ms > INT64_MAX - (int64_t)timeout_ms) {
		return -EOVERFLOW;
	}
	int64_t deadline = started_ms + (int64_t)timeout_ms;
	unsigned char nonce[16], key[25], accept[29], digest[20];
	char hash_input[61];
	size_t encoded = 0, digest_size = 0;
	if (sys_csrand_get(nonce, sizeof(nonce)) != 0 ||
	    base64_encode(key, sizeof(key), &encoded, nonce, sizeof(nonce)) != 0 || encoded != 24) {
		return -EIO;
	}
	key[24] = 0;
	int n = snprintf(hash_input, sizeof(hash_input), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
			 key);
	if (n != 60 ||
	    psa_hash_compute(PSA_ALG_SHA_1, (const uint8_t *)hash_input, 60, digest, sizeof(digest),
			     &digest_size) != PSA_SUCCESS ||
	    digest_size != 20 ||
	    base64_encode(accept, sizeof(accept), &encoded, digest, digest_size) != 0 ||
	    encoded != 28) {
		return -EIO;
	}
	accept[28] = 0;
	n = snprintf(storage->headers, sizeof(storage->headers),
		     "GET " OTAFLEET_WSS_PATH " HTTP/1.1\r\nHost: %s\r\n"
		     "Upgrade: websocket\r\nConnection: Upgrade\r\n"
		     "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\n"
		     "Sec-WebSocket-Protocol: " OTAFLEET_WSS_PROTOCOL "\r\n\r\n",
		     host, key);
	if (n < 0 || (size_t)n >= sizeof(storage->headers)) {
		return -EMSGSIZE;
	}
	/* Cap individual socket waits as well as the overall operation. The owner
	 * must also bound the outer DNS/TCP/TLS phases before calling this helper.
	 */
	int wait_ms = timeout_ms > 1000 ? 1000 : timeout_ms;
	struct timeval wait = {.tv_sec = wait_ms / 1000, .tv_usec = (wait_ms % 1000) * 1000};
	if (zsock_setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) < 0 ||
	    zsock_setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait)) < 0) {
		return -EIO;
	}
	size_t sent = 0;
	while (sent < (size_t)n) {
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}
		ssize_t amount =
			zsock_send(socket_fd, storage->headers + sent, (size_t)n - sent, 0);
		if (amount < 0 && (errno == EAGAIN || errno == EINTR)) {
			continue;
		}
		if (amount <= 0 || (size_t)amount > (size_t)n - sent) {
			return -EIO;
		}
		sent += (size_t)amount;
	}
	size_t received = 0;
	while (received < sizeof(storage->headers)) {
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}
		/* One byte prevents consuming the first inner TLS/frame bytes together
		 * with the HTTP headers. TLS record buffering stays in the outer socket.
		 */
		ssize_t amount = zsock_recv(socket_fd, storage->headers + received, 1, 0);
		if (amount < 0 && (errno == EAGAIN || errno == EINTR)) {
			continue;
		}
		if (amount != 1) {
			return -EIO;
		}
		received++;
		if (received >= 4 && memcmp(storage->headers + received - 4, "\r\n\r\n", 4) == 0) {
			int ret = otafleet_wss_validate_upgrade(storage->headers, received,
								(const char *)accept);
			if (ret != 0) {
				return ret;
			}
			/* Owner closes this descriptor exactly once with a finite deadline;
			 * receiving peer CLOSE does not release the context underneath it.
			 */
			return websocket_register_client_owned(socket_fd,
							       storage->websocket_scratch,
							       sizeof(storage->websocket_scratch));
		}
	}
	return -EMSGSIZE;
}
