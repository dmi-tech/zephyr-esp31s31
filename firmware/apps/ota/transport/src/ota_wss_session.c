/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_session.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/websocket.h>

void otafleet_ota_wss_session_init(struct otafleet_ota_wss_session *session)
{
	if (session == NULL) {
		return;
	}
	memset(session, 0, sizeof(*session));
	session->outer_fd = -1;
	session->websocket_fd = -1;
	session->initialized = true;
}

void otafleet_ota_wss_session_close(struct otafleet_ota_wss_session *session)
{
	if (session == NULL || !session->initialized) {
		return;
	}
	int outer = session->outer_fd;
	int websocket = session->websocket_fd;
	bool graceful = session->ready && session->inner.bio.failure == 0;
	/* Invalidate before releasing. Even a failed close consumes ownership. */
	session->outer_fd = -1;
	session->websocket_fd = -1;
	session->ready = false;
	otafleet_ota_wss_tls_free(&session->inner);
	if (websocket >= 0) {
		if (graceful) {
			(void)websocket_close_client_owned(websocket, 0);
		} else {
			/* Never append a CLOSE frame to a possibly poisoned TLS stream. */
			(void)zsock_close(websocket);
		}
	}
	if (outer >= 0) {
		(void)zsock_close(outer);
	}
	memset(&session->upgrade, 0, sizeof(session->upgrade));
}

int otafleet_ota_wss_session_open_verified(struct otafleet_ota_wss_session *session, int outer_fd,
					   const char *relay_host, const char *gateway_host,
					   int ca_tag, int identity_tag, int32_t timeout_ms,
					   void (*progress)(void))
{
	if (session == NULL || !session->initialized || session->ready || session->outer_fd >= 0 ||
	    session->websocket_fd >= 0 || outer_fd < 0 || ca_tag <= 0 || identity_tag <= 0 ||
	    timeout_ms <= 0 || otafleet_wss_validate_host(relay_host) != 0 ||
	    otafleet_wss_validate_host(gateway_host) != 0) {
		return -EINVAL;
	}
	int64_t started_ms = k_uptime_get();
	if (started_ms > INT64_MAX - (int64_t)timeout_ms) {
		return -EOVERFLOW;
	}
	int64_t deadline = started_ms + (int64_t)timeout_ms;
	session->outer_fd = outer_fd;
	otafleet_ota_wss_tls_init(&session->inner);
	int result = otafleet_wss_upgrade_verified_tls(outer_fd, relay_host, &session->upgrade,
						       timeout_ms);
	if (result < 0) {
		goto fail;
	}
	if (result == outer_fd) {
		result = -EPROTO;
		goto fail;
	}
	session->websocket_fd = result;
	int64_t remaining = deadline - k_uptime_get();
	if (remaining <= 0 || remaining > INT32_MAX) {
		result = remaining <= 0 ? -ETIMEDOUT : -EOVERFLOW;
		goto fail;
	}
	result = otafleet_ota_wss_tls_open(&session->inner, session->websocket_fd, gateway_host,
					   ca_tag, identity_tag, (int32_t)remaining, progress);
	if (result != 0) {
		goto fail;
	}
	if (k_uptime_get() >= deadline) {
		result = -ETIMEDOUT;
		goto fail;
	}
	session->ready = true;
	return 0;
fail:
	otafleet_ota_wss_session_close(session);
	return result < 0 ? result : -EIO;
}
