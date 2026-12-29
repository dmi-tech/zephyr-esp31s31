/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_UPGRADE_H_
#define OTAFLEET_ESP32S3_OTA_WSS_UPGRADE_H_
#include <stddef.h>
#include <stdint.h>
#define OTAFLEET_WSS_PATH         "/device-tunnel/v1/gateway"
#define OTAFLEET_WSS_PROTOCOL     "otafleet.mtls.v1"
#define OTAFLEET_WSS_HEADER_LIMIT 2048U
int otafleet_wss_validate_upgrade(const char *headers, size_t length, const char *expected_accept);
int otafleet_wss_validate_host(const char *host);
/* Upgrade an already connected, CA/hostname-verified outer TLS socket.
 * Storage and the returned WebSocket descriptor live until session close.
 * This does NOT open/verify the outer TLS connection for the caller.
 */
struct otafleet_wss_upgrade_storage {
	char headers[OTAFLEET_WSS_HEADER_LIMIT];
	unsigned char websocket_scratch[1024];
};
int otafleet_wss_upgrade_verified_tls(int socket_fd, const char *host,
				      struct otafleet_wss_upgrade_storage *storage,
				      int32_t timeout_ms);
#endif
