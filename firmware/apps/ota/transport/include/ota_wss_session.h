/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WSS_SESSION_H_
#define OTAFLEET_ESP32S3_OTA_WSS_SESSION_H_
#include <ota_wss_tls.h>
#include <ota_wss_upgrade.h>

/* Single-task, caller-owned storage; never allocate on the OTA task stack.
 * Init once before use, then close before reuse. No concurrent operations.
 */
struct otafleet_ota_wss_session {
	struct otafleet_ota_wss_tls inner;
	struct otafleet_wss_upgrade_storage upgrade;
	int outer_fd;
	int websocket_fd;
	bool initialized;
	bool ready;
};
void otafleet_ota_wss_session_init(struct otafleet_ota_wss_session *session);
void otafleet_ota_wss_session_close(struct otafleet_ota_wss_session *session);
/* Internal adoption API, not an outer TLS connector. Caller MUST have already
 * validated outer CA/hostname/time for relay_host. Invalid arguments retain
 * caller ownership. Once accepted, session owns outer_fd even on failure.
 * The upgrade and inner mTLS share one total timeout; only the Gateway mTLS
 * identity authorizes device access. No identity headers replace it.
 */
int otafleet_ota_wss_session_open_verified(struct otafleet_ota_wss_session *session, int outer_fd,
					   const char *relay_host, const char *gateway_host,
					   int ca_tag, int identity_tag, int32_t timeout_ms,
					   void (*progress)(void));
#endif
