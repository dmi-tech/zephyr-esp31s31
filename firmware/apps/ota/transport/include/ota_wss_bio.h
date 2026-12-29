/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_BIO_H_
#define OTAFLEET_ESP32S3_OTA_WSS_BIO_H_
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One owner/task per connection. No heap allocation and no shared globals.
 * The owner must first validate outer HTTPS and the negotiated subprotocol.
 * Attach these callbacks only to an inner mbedTLS context configured with
 * VERIFY_REQUIRED, Gateway hostname/CA and this device's own certificate/key.
 * The owner retains both sockets and must close both on any fatal error.
 */
struct otafleet_ota_wss_bio {
	int fd;
	int failure;
	int64_t deadline_ms;
	uint64_t frame_remaining;
	uint32_t frame_flags;
	size_t message_bytes;
	size_t used;
	size_t offset;
	bool fragmented;
	bool closed;
	uint8_t pending[512];
};
int otafleet_ota_wss_bio_init(struct otafleet_ota_wss_bio *bio, int websocket_fd,
			      int32_t timeout_ms);
/* Signatures match mbedtls_ssl_set_bio's send and receive callbacks. */
int otafleet_ota_wss_send(void *context, const unsigned char *data, size_t length);
int otafleet_ota_wss_recv(void *context, unsigned char *data, size_t length);
#endif
