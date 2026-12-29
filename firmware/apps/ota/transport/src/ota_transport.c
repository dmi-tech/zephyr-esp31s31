/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_transport.h>
#include <ota_wire.h>
#include <ota_wifi_remote.h>
#include <dns_resolver.h>
#if defined(CONFIG_OTAFLEET_OTA_PUBLIC_RELAY)
#include <ota_wss_http.h>
#endif
#include <ota_recovery.h>
#include <ota_watchdog.h>

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <psa/crypto.h>
#include <zephyr/dfu/flash_img.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/client.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/storage/flash_map.h>

#define CONTROL_HTTP_TIMEOUT_MS    CONFIG_OTAFLEET_OTA_CONTROL_HTTP_TIMEOUT_MS
#define CONTROL_REQUEST_TIMEOUT_MS CONFIG_OTAFLEET_OTA_CONTROL_REQUEST_TIMEOUT_MS

_Static_assert(CONTROL_HTTP_TIMEOUT_MS > 0 && CONTROL_HTTP_TIMEOUT_MS <= INT32_MAX,
	       "control HTTP timeout must fit Zephyr int32_t milliseconds");
_Static_assert(LONG_MAX >= 999000L, "timeval microseconds must fit suseconds_t");
#define ARTIFACT_HTTP_TIMEOUT_MS CONFIG_OTAFLEET_OTA_ARTIFACT_HTTP_TIMEOUT_MS
#define HTTP_RX_BUFFER_SIZE      1024U

LOG_MODULE_REGISTER(otafleet_ota_transport, LOG_LEVEL_INF);

struct response_collector {
	uint8_t *output;
	size_t capacity;
	size_t length;
	uint16_t status;
	bool complete;
};

struct artifact_stream {
	struct flash_img_context flash;
	psa_hash_operation_t hash;
	uint32_t expected_size;
	uint32_t received;
	uint16_t status;
	int error;
};

struct https_url {
	char host[OTAFLEET_CONTROL_HOST_MAX];
	char port[OTAFLEET_CONTROL_PORT_MAX];
	char path[OTAFLEET_OTA_URL_MAX];
};

static uint8_t http_rx_buffer[HTTP_RX_BUFFER_SIZE];
static char reconciliation_response[HTTP_RX_BUFFER_SIZE];

static int https_stage_error(const char *stage, int result)
{
	/* Stage-only diagnostics contain no certificate, key, token, URL path or
	 * tenant data. Keep them in production so a failed connection can be
	 * attributed without rebuilding a special debug image.
	 */
	LOG_ERR("HTTPS %s failed: %d", stage, result);
	return result;
}

static int transport_tls_lock(uint32_t timeout_ms)
{
	return otafleet_ota_tls_lock_timeout(timeout_ms);
}

static void transport_tls_unlock(void)
{
	otafleet_ota_tls_unlock();
}

static void transport_progress(void)
{
	(void)otafleet_ota_watchdog_feed();
}

static int sha256(const uint8_t *data, size_t length, uint8_t digest[32])
{
	size_t digest_length = 0U;

	return psa_hash_compute(PSA_ALG_SHA_256, data, length, digest, 32U, &digest_length) ==
				       PSA_SUCCESS &&
			       digest_length == 32U
		       ? 0
		       : -EIO;
}

static int deterministic_uuid(const char *identity, uint32_t sequence,
			      char output[OTAFLEET_OTA_ID_MAX])
{
	char material[OTAFLEET_OTA_ID_MAX + 16U];
	uint8_t digest[32];
	int length;

	length = snprintf(material, sizeof(material), "%s:%u", identity, sequence);
	if (length < 0 || (size_t)length >= sizeof(material) ||
	    sha256((const uint8_t *)material, (size_t)length, digest) != 0) {
		return -EIO;
	}
	digest[6] = (uint8_t)((digest[6] & 0x0fU) | 0x40U);
	digest[8] = (uint8_t)((digest[8] & 0x3fU) | 0x80U);
	length = snprintf(output, OTAFLEET_OTA_ID_MAX,
			  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
			  "%02x%02x%02x%02x%02x%02x",
			  digest[0], digest[1], digest[2], digest[3], digest[4], digest[5],
			  digest[6], digest[7], digest[8], digest[9], digest[10], digest[11],
			  digest[12], digest[13], digest[14], digest[15]);
	return length == 36 ? 0 : -EIO;
}

static int64_t request_deadline_from_timeout(uint32_t timeout_ms)
{
	int64_t now = k_uptime_get();

	return now > INT64_MAX - timeout_ms ? INT64_MAX : now + timeout_ms;
}

static uint32_t request_budget_remaining_ms(int64_t monotonic_deadline_ms)
{
	int64_t now = k_uptime_get();
	int64_t remaining;

	if (now >= monotonic_deadline_ms) {
		return 0U;
	}
	remaining = monotonic_deadline_ms - now;
	return remaining > UINT32_MAX ? UINT32_MAX : (uint32_t)remaining;
}

static uint32_t request_io_timeout_ms(int64_t monotonic_deadline_ms)
{
	uint32_t remaining = request_budget_remaining_ms(monotonic_deadline_ms);

	return remaining < CONTROL_HTTP_TIMEOUT_MS ? remaining : CONTROL_HTTP_TIMEOUT_MS;
}

static int https_connect_with_identity(const struct otafleet_ota_provisioning *provisioning,
				       const char *host, const char *port,
				       int64_t monotonic_deadline_ms, int32_t ca_tag,
				       bool send_identity)
{
	struct zsock_addrinfo *addresses = NULL;
	sec_tag_t tags[2] = {
		(sec_tag_t)ca_tag,
		(sec_tag_t)provisioning->tls_identity_tag,
	};
	struct timeval io_timeout;
	uint32_t timeout_ms;
	int socket_fd = -1;
	int result;

	timeout_ms = request_io_timeout_ms(monotonic_deadline_ms);
	if (timeout_ms == 0U) {
		return https_stage_error("budget", -ETIMEDOUT);
	}
	result = transport_tls_lock(timeout_ms);
	if (result != 0) {
		return https_stage_error("lock", -EBUSY);
	}
	result = otafleet_dns_resolve_ipv4(host, port, &addresses);
	if (result != 0) {
		transport_tls_unlock();
		return https_stage_error("dns", result);
	}
	timeout_ms = request_io_timeout_ms(monotonic_deadline_ms);
	if (timeout_ms == 0U) {
		result = https_stage_error("dns-timeout", -ETIMEDOUT);
		goto out;
	}
	/* DNS, credential validation and TCP/TLS are separate healthy progress
	 * points. Do not let their combined latency consume one IWDG window.
	 */
	transport_progress();
	/* The production ingress is TLS 1.3-only. Requiring that version on the
	 * device prevents a silent downgrade and makes policy drift fail closed.
	 */
	socket_fd = zsock_socket(addresses->ai_family, SOCK_STREAM, IPPROTO_TLS_1_3);
	if (socket_fd < 0) {
		result = -errno;
		(void)https_stage_error("socket", result);
		goto out;
	}
	LOG_DBG("TLS credentials begin");
	result = zsock_setsockopt(socket_fd, SOL_TLS, TLS_SEC_TAG_LIST, tags,
				  send_identity ? sizeof(tags) : sizeof(tags[0]));
	if (result < 0) {
		result = -errno;
		(void)https_stage_error("credentials", result);
		goto out;
	}
	if (request_budget_remaining_ms(monotonic_deadline_ms) == 0U) {
		result = https_stage_error("credentials-timeout", -ETIMEDOUT);
		goto out;
	}
	/* Tag installation synchronously validates protected-storage credentials.
	 * Feed only after that phase completes, never while it is stalled, and
	 * retain the original request deadline across the following connect.
	 */
	transport_progress();
	LOG_DBG("TLS credentials complete");
	int peer_verify = TLS_PEER_VERIFY_REQUIRED;
	if (zsock_setsockopt(socket_fd, SOL_TLS, TLS_PEER_VERIFY, &peer_verify,
			     sizeof(peer_verify)) < 0) {
		result = https_stage_error("peer-verification", -errno);
		goto out;
	}
	result = zsock_setsockopt(socket_fd, SOL_TLS, TLS_HOSTNAME, host, strlen(host) + 1U);
	if (result < 0) {
		result = -errno;
		(void)https_stage_error("hostname", result);
		goto out;
	}
	timeout_ms = request_io_timeout_ms(monotonic_deadline_ms);
	if (timeout_ms == 0U) {
		result = https_stage_error("connect-budget", -ETIMEDOUT);
		goto out;
	}
	io_timeout.tv_sec = timeout_ms / 1000U;
	/* The remainder is at most 999, so microseconds are at most 999000. */
	io_timeout.tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U);
	/* Recompute both I/O limits after credential validation, which consumes
	 * the same absolute request budget as TCP and the TLS handshake.
	 */
	result = zsock_setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &io_timeout,
				  sizeof(io_timeout));
	if (result < 0) {
		result = -errno;
		(void)https_stage_error("receive-timeout", result);
		goto out;
	}
	result = zsock_setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &io_timeout,
				  sizeof(io_timeout));
	if (result < 0) {
		result = -errno;
		(void)https_stage_error("send-timeout", result);
		goto out;
	}
	LOG_DBG("TLS connect begin");
	result = zsock_connect(socket_fd, addresses->ai_addr, addresses->ai_addrlen);
	if (result < 0) {
		result = -errno;
		(void)https_stage_error("connect", result);
		goto out;
	}
	if (request_budget_remaining_ms(monotonic_deadline_ms) == 0U) {
		result = https_stage_error("connect-timeout", -ETIMEDOUT);
		goto out;
	}
	LOG_DBG("TLS connect complete");
	result = socket_fd;
	socket_fd = -1;
	/* DNS, TCP and TLS completed; start a fresh watchdog window for HTTP. */
	transport_progress();

out:
	if (socket_fd >= 0) {
		(void)zsock_close(socket_fd);
	}
	otafleet_dns_release(addresses);
	if (result < 0) {
		transport_tls_unlock();
	}
	return result;
}

static void https_disconnect(int socket_fd)
{
	(void)zsock_close(socket_fd);
	transport_tls_unlock();
}

static int https_connect(const struct otafleet_ota_provisioning *provisioning, const char *host,
			 const char *port, int64_t deadline)
{
	return https_connect_with_identity(provisioning, host, port, deadline,
					   provisioning->tls_ca_tag, true);
}

static void clear_control_buffer(void)
{
	volatile uint8_t *buffer = http_rx_buffer;
	for (size_t i = 0; i < sizeof(http_rx_buffer); ++i) {
		buffer[i] = 0;
	}
}

/* The OTA TLS lock owns the static buffers and session across both nested
 * connections. Every accepted socket is closed exactly once before unlock.
 */
static int control_http_request(const struct otafleet_ota_provisioning *p,
				struct http_request *request, int64_t deadline, void *user_data)
{
	int socket_fd;
	int result;
	uint32_t timeout_ms;

	if (p->control_relay_host[0] != '\0') {
#if defined(CONFIG_OTAFLEET_OTA_PUBLIC_RELAY)
		static struct otafleet_ota_wss_session session __attribute__((
			section(CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION)));
		if (otafleet_wss_validate_host(p->control_relay_host) != 0 ||
		    otafleet_wss_validate_host(p->control_host) != 0 || p->tls_ca_tag <= 0 ||
		    p->tls_identity_tag <= 0) {
			return -EINVAL;
		}

		/* The device certificate is presented only to the inner gateway. */
		socket_fd = https_connect_with_identity(p, p->control_relay_host, p->control_port,
							deadline, p->relay_ca_tag, false);
		if (socket_fd < 0) {
			return socket_fd;
		}
		timeout_ms = request_budget_remaining_ms(deadline);
		if (timeout_ms == 0U || timeout_ms > INT32_MAX) {
			https_disconnect(socket_fd);
			return -ETIMEDOUT;
		}
		otafleet_ota_wss_session_init(&session);
		result = otafleet_ota_wss_session_open_verified(
			&session, socket_fd, p->control_relay_host, p->control_host, p->tls_ca_tag,
			p->tls_identity_tag, (int32_t)timeout_ms, transport_progress);
		if (result != 0) {
			result = https_stage_error("relay-upgrade-or-inner-mtls", result);
		}
		/* Validated arguments transfer socket ownership even on failure. */
		if (result == 0) {
			timeout_ms = request_io_timeout_ms(deadline);
			result = timeout_ms == 0U ? -ETIMEDOUT
						  : otafleet_ota_wss_http_request(
							    &session, request, (int32_t)timeout_ms,
							    user_data, transport_progress);
			if (result < 0) {
				result = https_stage_error("control-http-over-relay", result);
			}
		}
		otafleet_ota_wss_session_close(&session);
		clear_control_buffer();
		transport_tls_unlock();
		return result;
#else
		return -ENOTSUP;
#endif
	}
	socket_fd = https_connect(p, p->control_host, p->control_port, deadline);
	if (socket_fd < 0) {
		return socket_fd;
	}
	timeout_ms = request_io_timeout_ms(deadline);
	if (timeout_ms == 0U) {
		result = -ETIMEDOUT;
	} else {
		/* request_io_timeout_ms() is capped by CONTROL_HTTP_TIMEOUT_MS. */
		result = http_client_req(socket_fd, request, (int32_t)timeout_ms, user_data);
	}
	clear_control_buffer();
	https_disconnect(socket_fd);
	return result;
}

static int collect_response(struct http_response *response, enum http_final_call final_data,
			    void *user_data)
{
	struct response_collector *collector = user_data;

	collector->status = response->http_status_code;
	if (response->body_frag_len > collector->capacity - collector->length) {
		return -ENOSPC;
	}
	if (response->body_frag_len > 0U) {
		memcpy(collector->output + collector->length, response->body_frag_start,
		       response->body_frag_len);
		collector->length += response->body_frag_len;
	}
	collector->complete = final_data == HTTP_DATA_FINAL;
	return 0;
}

static int url_encode_component(const char *input, char *output, size_t output_size)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t used = 0U;

	for (size_t i = 0U; input[i] != '\0'; ++i) {
		const unsigned char character = (unsigned char)input[i];
		const bool unreserved = (character >= 'a' && character <= 'z') ||
					(character >= 'A' && character <= 'Z') ||
					(character >= '0' && character <= '9') ||
					character == '-' || character == '_' || character == '.' ||
					character == '~';

		if (unreserved) {
			if (used + 1U >= output_size) {
				return -ENOSPC;
			}
			output[used++] = (char)character;
		} else {
			if (used + 3U >= output_size) {
				return -ENOSPC;
			}
			output[used++] = '%';
			output[used++] = hex[character >> 4U];
			output[used++] = hex[character & 0x0fU];
		}
	}
	if (used >= output_size) {
		return -ENOSPC;
	}
	output[used] = '\0';
	return 0;
}

int otafleet_ota_poll_command_with_deadline(const struct otafleet_ota_provisioning *provisioning,
					    const char *after_cursor, char *response,
					    size_t response_size, size_t *response_length,
					    int64_t monotonic_deadline_ms)
{
	const char *headers[7];
	struct response_collector collector = {
		.output = (uint8_t *)response,
		.capacity = response_size - 1U,
	};
	struct http_request request = {0};
	char executor[OTAFLEET_OTA_ID_MAX * 3U];
	char cursor[OTAFLEET_OTA_CURSOR_MAX * 3U];
	char path[4096];
	char tenant_header[96];
	char executor_header[96];
	char correlation_header[96];
	char correlation_id[OTAFLEET_OTA_ID_MAX];
	int result;

	if (provisioning == NULL || after_cursor == NULL || response == NULL ||
	    response_size < 2U || response_length == NULL) {
		return -EINVAL;
	}
	if (deterministic_uuid(provisioning->executor_id, (uint32_t)strlen(after_cursor),
			       correlation_id) != 0 ||
	    snprintf(tenant_header, sizeof(tenant_header), "X-Tenant-ID: %s\r\n",
		     provisioning->tenant_id) >= (int)sizeof(tenant_header) ||
	    snprintf(executor_header, sizeof(executor_header), "X-Executor-ID: %s\r\n",
		     provisioning->executor_id) >= (int)sizeof(executor_header) ||
	    snprintf(correlation_header, sizeof(correlation_header), "X-Correlation-ID: %s\r\n",
		     correlation_id) >= (int)sizeof(correlation_header)) {
		return -ENOSPC;
	}
	headers[0] = "Accept: application/json\r\n";
	headers[1] = "X-OTAFleet-Schema: dmi.otafleet.ota-executor-request.v2\r\n";
	headers[2] = tenant_header;
	headers[3] = executor_header;
	headers[4] = correlation_header;
	/* Keep the inner HTTP connection alive until the response parser has
	 * consumed its status. The WSS session owner closes it immediately after
	 * this request; asking the Gateway to close first races a bodyless 204 with
	 * the outer WebSocket FIN on some Zephyr network drivers.
	 */
	headers[5] = "Connection: keep-alive\r\n";
	headers[6] = NULL;
	result = url_encode_component(provisioning->executor_id, executor, sizeof(executor));
	if (result != 0) {
		return result;
	}
	result = url_encode_component(after_cursor, cursor, sizeof(cursor));
	if (result != 0) {
		return result;
	}
	result = snprintf(path, sizeof(path), "/api/v2/ota-executors/%s/commands?cursor=%s&limit=1",
			  executor, cursor);
	if (result < 0 || (size_t)result >= sizeof(path)) {
		return -ENOSPC;
	}
	request.method = HTTP_GET;
	request.url = path;
	request.host = provisioning->control_host;
	request.port = provisioning->control_port;
	request.protocol = "HTTP/1.1";
	request.header_fields = headers;
	request.response = collect_response;
	request.recv_buf = http_rx_buffer;
	request.recv_buf_len = sizeof(http_rx_buffer);
	result = control_http_request(provisioning, &request, monotonic_deadline_ms, &collector);
	if (result < 0) {
		return result;
	}
	if (collector.status == 204U) {
		return -ENOMSG;
	}
	/* Command cursors are deliberately bound to the server-side signing
	 * authority.  A control-plane key rotation invalidates a cursor without
	 * invalidating the device identity or the OTA transaction journal.  Keep
	 * that condition distinct so the caller can durably clear only the cursor
	 * and retry from the beginning of its tenant/executor stream.
	 */
	if (collector.status == 409U) {
		return -ESTALE;
	}
	if (collector.status != 200U || !collector.complete) {
		return -EPROTO;
	}
	response[collector.length] = '\0';
	*response_length = collector.length;
	return 0;
}

int otafleet_ota_poll_command(const struct otafleet_ota_provisioning *provisioning,
			      const char *after_cursor, char *response, size_t response_size,
			      size_t *response_length)
{
	return otafleet_ota_poll_command_with_deadline(
		provisioning, after_cursor, response, response_size, response_length,
		request_deadline_from_timeout(CONTROL_REQUEST_TIMEOUT_MS));
}

#if defined(CONFIG_OTAFLEET_WIFI_REMOTE_CONFIG)
int otafleet_wifi_transport_sync(const struct otafleet_ota_provisioning *p, const char *body,
				 char *response, size_t capacity, size_t *length)
{
	struct response_collector collector = {.output = (uint8_t *)response,
					       .capacity = capacity - 1U};
	char path[160], tenant[96], executor[96], correlation[96];
	char id[OTAFLEET_OTA_ID_MAX];
	const char *headers[6];
	struct http_request request = {0};
	int64_t deadline = request_deadline_from_timeout(CONTROL_REQUEST_TIMEOUT_MS);
	int result;
	if (p == NULL || body == NULL || response == NULL || capacity < 2U || length == NULL ||
	    strlen(body) > 767U) {
		return -EINVAL;
	}
	if (deterministic_uuid(p->executor_id, (uint32_t)k_uptime_get(), id) != 0) {
		return -EINVAL;
	}
	if (snprintf(path, sizeof(path), "/api/v2/ota-executors/%s/wifi-config/sync",
		     p->executor_id) >= (int)sizeof(path) ||
	    snprintf(tenant, sizeof(tenant), "X-Tenant-ID: %s\r\n", p->tenant_id) >=
		    (int)sizeof(tenant) ||
	    snprintf(executor, sizeof(executor), "X-Executor-ID: %s\r\n", p->executor_id) >=
		    (int)sizeof(executor) ||
	    snprintf(correlation, sizeof(correlation), "X-Correlation-ID: %s\r\n", id) >=
		    (int)sizeof(correlation)) {
		return -ENOSPC;
	}
	headers[0] = "Accept: application/json\r\n";
	headers[1] = tenant;
	headers[2] = executor;
	headers[3] = correlation;
	headers[4] = "Connection: keep-alive\r\n";
	headers[5] = NULL;
	otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_HTTP, 0U);
	request.method = HTTP_POST;
	request.url = path;
	request.host = p->control_host;
	request.port = p->control_port;
	request.protocol = "HTTP/1.1";
	request.header_fields = headers;
	request.content_type_value = "application/json";
	request.payload = body;
	request.payload_len = strlen(body);
	request.response = collect_response;
	request.recv_buf = http_rx_buffer;
	request.recv_buf_len = sizeof(http_rx_buffer);
	result = control_http_request(p, &request, deadline, &collector);
	otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_HTTP, collector.status);
	/* OTA task is the only user of this response buffer. */
	volatile uint8_t *wipe = http_rx_buffer;
	for (size_t i = 0; i < sizeof(http_rx_buffer); ++i) {
		wipe[i] = 0;
	}
	if (result < 0) {
		return result;
	}
	if (collector.status == 204U) {
		return -ENOMSG;
	}
	if (collector.status != 200U || !collector.complete) {
		return -EPROTO;
	}
	response[collector.length] = '\0';
	*length = collector.length;
	return 0;
}
#endif

static int time_ms_rfc3339(int64_t timestamp_ms, char output[40])
{
	time_t seconds = (time_t)(timestamp_ms / 1000);
	struct tm calendar;
	int length;

	if (seconds <= 0 || gmtime_r(&seconds, &calendar) == NULL) {
		return -ENODATA;
	}
	length = snprintf(output, 40U, "%04d-%02d-%02dT%02d:%02d:%02dZ", calendar.tm_year + 1900,
			  calendar.tm_mon + 1, calendar.tm_mday, calendar.tm_hour, calendar.tm_min,
			  calendar.tm_sec);
	return length > 0 && length < 40 ? 0 : -ENOSPC;
}

static int ignore_response(struct http_response *response, enum http_final_call final_data,
			   void *user_data)
{
	struct response_collector *collector = user_data;

	collector->status = response->http_status_code;
	collector->complete = final_data == HTTP_DATA_FINAL;
	return 0;
}

static int event_values(const char *code, const char **event_type, const char **status)
{
	if (strcmp(code, "accepted") == 0) {
		*event_type = "transaction.accepted";
		*status = "queued";
	} else if (strcmp(code, "artifact_verified") == 0) {
		*event_type = "transaction.ready";
		*status = "ready";
	} else if (strcmp(code, "committed") == 0) {
		*event_type = "transaction.committed";
		*status = "committed";
	} else if (strcmp(code, "boot_rejected") == 0) {
		*event_type = "transaction.failed";
		*status = "failed";
	} else if (strcmp(code, "expired") == 0) {
		*event_type = "transaction.expired";
		*status = "expired";
	} else {
		return -EINVAL;
	}
	return 0;
}

static bool reconciliation_digest_valid(const char *value)
{
	if (value == NULL || strlen(value) != OTAFLEET_OTA_SHA256_HEX_LEN) {
		return false;
	}
	for (size_t index = 0U; index < OTAFLEET_OTA_SHA256_HEX_LEN; ++index) {
		char character = value[index];

		if (!((character >= '0' && character <= '9') ||
		      (character >= 'a' && character <= 'f'))) {
			return false;
		}
	}
	return true;
}

static bool server_timeout_matches(const struct otafleet_ota_durable_state *state,
				   const struct otafleet_ota_event_reconciliation *event,
				   const char *code)
{
	const struct otafleet_ota_request *active = &state->active_request;

	if (strcmp(code, "expired") != 0 ||
	    (state->phase != OTAFLEET_OTA_PHASE_ACCEPTED &&
	     state->phase != OTAFLEET_OTA_PHASE_DOWNLOADING &&
	     state->phase != OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED) ||
	    event->sequence < state->next_event_sequence ||
	    strcmp(event->transaction_id, active->transaction_id) != 0 ||
	    strcmp(event->request_sha256, active->request_sha256) != 0 ||
	    strcmp(event->route_sha256, active->route_sha256) != 0 ||
	    strcmp(event->type, "transaction.expired") != 0 ||
	    strcmp(event->status, "expired") != 0 ||
	    strcmp(event->last_code, "command_timeout") != 0 ||
	    !reconciliation_digest_valid(event->event_sha256) || strlen(event->event_id) != 36U) {
		return false;
	}
	for (size_t index = 0U; index < 36U; ++index) {
		const char character = event->event_id[index];
		const bool separator = index == 8U || index == 13U || index == 18U || index == 23U;

		if (separator ? character != '-'
			      : !((character >= '0' && character <= '9') ||
				  (character >= 'a' && character <= 'f'))) {
			return false;
		}
	}
	return true;
}

int otafleet_ota_reconcile_event(const struct otafleet_ota_provisioning *provisioning,
				 struct otafleet_ota_durable_state *state, const char *code)
{
	const char *event_type;
	const char *status;
	const struct otafleet_ota_request *active;
	const char *headers[6];
	struct response_collector collector = {
		.output = (uint8_t *)reconciliation_response,
		.capacity = sizeof(reconciliation_response) - 1U,
	};
	struct http_request request = {0};
	struct otafleet_ota_event_reconciliation reconciliation = {0};
	char executor[OTAFLEET_OTA_ID_MAX * 3U];
	char transaction[OTAFLEET_OTA_ID_MAX * 3U];
	char event_id[OTAFLEET_OTA_ID_MAX];
	char path[512];
	char tenant_header[96];
	char executor_header[96];
	char correlation_header[96];
	int64_t deadline;
	int result;

	if (provisioning == NULL || state == NULL || code == NULL ||
	    state->next_event_sequence == 0U || event_values(code, &event_type, &status) != 0) {
		return -EINVAL;
	}
	active = &state->active_request;
	if (url_encode_component(provisioning->executor_id, executor, sizeof(executor)) != 0 ||
	    url_encode_component(active->transaction_id, transaction, sizeof(transaction)) != 0 ||
	    deterministic_uuid(active->transaction_id, state->next_event_sequence, event_id) != 0 ||
	    snprintf(path, sizeof(path), "/api/v2/ota-executors/%s/transactions/%s/reconciliation",
		     executor, transaction) >= (int)sizeof(path) ||
	    snprintf(tenant_header, sizeof(tenant_header), "X-Tenant-ID: %s\r\n",
		     provisioning->tenant_id) >= (int)sizeof(tenant_header) ||
	    snprintf(executor_header, sizeof(executor_header), "X-Executor-ID: %s\r\n",
		     provisioning->executor_id) >= (int)sizeof(executor_header) ||
	    snprintf(correlation_header, sizeof(correlation_header), "X-Correlation-ID: %s\r\n",
		     active->correlation_id) >= (int)sizeof(correlation_header)) {
		return -ENOSPC;
	}
	headers[0] = "Accept: application/json\r\n";
	headers[1] = tenant_header;
	headers[2] = executor_header;
	headers[3] = correlation_header;
	headers[4] = "Connection: keep-alive\r\n";
	headers[5] = NULL;
	memset(reconciliation_response, 0, sizeof(reconciliation_response));
	deadline = request_deadline_from_timeout(CONTROL_REQUEST_TIMEOUT_MS);
	request.method = HTTP_GET;
	request.url = path;
	request.host = provisioning->control_host;
	request.port = provisioning->control_port;
	request.protocol = "HTTP/1.1";
	request.header_fields = headers;
	request.response = collect_response;
	request.recv_buf = http_rx_buffer;
	request.recv_buf_len = sizeof(http_rx_buffer);
	result = control_http_request(provisioning, &request, deadline, &collector);
	if (result < 0) {
		memset(reconciliation_response, 0, sizeof(reconciliation_response));
		return result;
	}
	if (collector.status == 404U) {
		memset(reconciliation_response, 0, sizeof(reconciliation_response));
		return -ENOENT;
	}
	if (collector.status != 200U || !collector.complete ||
	    collector.length >= sizeof(reconciliation_response)) {
		memset(reconciliation_response, 0, sizeof(reconciliation_response));
		return -EPROTO;
	}
	reconciliation_response[collector.length] = '\0';
	result = otafleet_ota_parse_event_reconciliation(reconciliation_response, collector.length,
							 &reconciliation);
	memset(reconciliation_response, 0, sizeof(reconciliation_response));
	/* The authenticated Gateway can expire a command before the board uploads
	 * its own expiry event. Its immutable command_timeout has a different event
	 * ID/body. Accept that terminal proof only for this signed request/route and
	 * a pre-arm phase; it releases the stale transaction, never confirms an OTA.
	 */
	if (result == 0 && server_timeout_matches(state, &reconciliation, code)) {
		return -EALREADY;
	}
	if (result != 0 || reconciliation.sequence != state->next_event_sequence ||
	    strcmp(reconciliation.transaction_id, active->transaction_id) != 0 ||
	    strcmp(reconciliation.event_id, event_id) != 0 ||
	    strcmp(reconciliation.request_sha256, active->request_sha256) != 0 ||
	    strcmp(reconciliation.route_sha256, active->route_sha256) != 0 ||
	    strcmp(reconciliation.type, event_type) != 0 ||
	    strcmp(reconciliation.status, status) != 0 ||
	    strcmp(reconciliation.last_code, code) != 0 ||
	    !reconciliation_digest_valid(reconciliation.event_sha256)) {
		return -ESTALE;
	}
	(void)snprintf(state->event_head_sha256, sizeof(state->event_head_sha256), "%s",
		       reconciliation.event_sha256);
	return 0;
}

static int prepare_pending_event(struct otafleet_ota_durable_state *state)
{
	int64_t event_time_ms;
	int result;

	if (state->pending_event_sequence == state->next_event_sequence &&
	    state->pending_event_occurred_at[0] != '\0') {
		return 0;
	}
	if (state->pending_event_sequence != 0U || state->pending_event_occurred_at[0] != '\0') {
		return -EBADMSG;
	}
	/* A transaction/sequence must replay with the same timestamp, body and
	 * digest after factory reprovision; otherwise the immutable server evidence
	 * correctly conflicts and the device can never advance.
	 */
	if (state->active_request.created_at_ms <= 0 || state->next_event_sequence == 0U ||
	    (int64_t)(state->next_event_sequence - 1U) >
		    (INT64_MAX - state->active_request.created_at_ms) / INT64_C(1000)) {
		return -ERANGE;
	}
	event_time_ms = state->active_request.created_at_ms +
			(int64_t)(state->next_event_sequence - 1U) * INT64_C(1000);
	result = time_ms_rfc3339(event_time_ms, state->pending_event_occurred_at);
	if (result != 0) {
		return result;
	}
	state->pending_event_sequence = state->next_event_sequence;
	result = otafleet_ota_durable_save(state);
	if (result != 0) {
		state->pending_event_sequence = 0U;
		state->pending_event_occurred_at[0] = '\0';
		otafleet_ota_state_seal(state);
	}
	return result;
}

static int build_event(struct otafleet_ota_durable_state *state, const char *code,
		       char event_id[OTAFLEET_OTA_ID_MAX], char *payload, size_t payload_size,
		       char event_sha256[65])
{
	const struct otafleet_ota_request *request = &state->active_request;
	const char *event_type;
	const char *status;
	const char *occurred_at = state->pending_event_occurred_at;
	char hash_input[2048];
	uint8_t digest[32];
	int length;

	if (event_values(code, &event_type, &status) != 0 ||
	    state->pending_event_sequence != state->next_event_sequence || occurred_at[0] == '\0' ||
	    deterministic_uuid(request->transaction_id, state->next_event_sequence, event_id) !=
		    0) {
		return -EINVAL;
	}
#define EVENT_FORMAT_NO_PREVIOUS                                                                   \
	"{\"schema\":\"dmi.otafleet.gateway-component-event.v1\","                                 \
	"\"event_id\":\"%s\",\"transaction_id\":\"%s\",\"sequence\":%u,"                           \
	"\"type\":\"%s\",\"source\":\"worker\",\"actor\":\"mcu-agent\","                           \
	"\"correlation_id\":\"%s\",\"occurred_at\":\"%s\",\"state\":{"                             \
	"\"schema\":\"dmi.otafleet.gateway-component-state.v1\","                                  \
	"\"transaction_id\":\"%s\",\"request_sha256\":\"%s\","                                     \
	"\"route_sha256\":\"%s\",\"status\":\"%s\",\"attempt\":1,"                                 \
	"\"sequence\":%u,\"last_event_sha256\":\"%s\",\"last_code\":\"%s\","                       \
	"\"created_at\":\"%s\",\"updated_at\":\"%s\"},\"sha256\":\"%s\"}"
#define EVENT_FORMAT_WITH_PREVIOUS                                                                 \
	"{\"schema\":\"dmi.otafleet.gateway-component-event.v1\","                                 \
	"\"event_id\":\"%s\",\"transaction_id\":\"%s\",\"sequence\":%u,"                           \
	"\"type\":\"%s\",\"source\":\"worker\",\"actor\":\"mcu-agent\","                           \
	"\"correlation_id\":\"%s\",\"previous_sha256\":\"%s\","                                    \
	"\"occurred_at\":\"%s\",\"state\":{"                                                       \
	"\"schema\":\"dmi.otafleet.gateway-component-state.v1\","                                  \
	"\"transaction_id\":\"%s\",\"request_sha256\":\"%s\","                                     \
	"\"route_sha256\":\"%s\",\"status\":\"%s\",\"attempt\":1,"                                 \
	"\"sequence\":%u,\"previous_sha256\":\"%s\","                                              \
	"\"last_event_sha256\":\"%s\",\"last_code\":\"%s\","                                       \
	"\"created_at\":\"%s\",\"updated_at\":\"%s\"},\"sha256\":\"%s\"}"
	if (state->event_head_sha256[0] == '\0') {
		length = snprintf(hash_input, sizeof(hash_input), EVENT_FORMAT_NO_PREVIOUS,
				  event_id, request->transaction_id, state->next_event_sequence,
				  event_type, request->correlation_id, occurred_at,
				  request->transaction_id, request->request_sha256,
				  request->route_sha256, status, state->next_event_sequence, "",
				  code, state->transaction_started_at, occurred_at, "");
	} else {
		length = snprintf(hash_input, sizeof(hash_input), EVENT_FORMAT_WITH_PREVIOUS,
				  event_id, request->transaction_id, state->next_event_sequence,
				  event_type, request->correlation_id, state->event_head_sha256,
				  occurred_at, request->transaction_id, request->request_sha256,
				  request->route_sha256, status, state->next_event_sequence,
				  state->event_head_sha256, "", code, state->transaction_started_at,
				  occurred_at, "");
	}
	if (length < 0 || (size_t)length >= sizeof(hash_input) ||
	    sha256((const uint8_t *)hash_input, (size_t)length, digest) != 0) {
		return -ENOSPC;
	}
	for (size_t i = 0U; i < sizeof(digest); ++i) {
		(void)snprintf(event_sha256 + i * 2U, 3U, "%02x", digest[i]);
	}
	event_sha256[64] = '\0';
	if (state->event_head_sha256[0] == '\0') {
		length = snprintf(payload, payload_size, EVENT_FORMAT_NO_PREVIOUS, event_id,
				  request->transaction_id, state->next_event_sequence, event_type,
				  request->correlation_id, occurred_at, request->transaction_id,
				  request->request_sha256, request->route_sha256, status,
				  state->next_event_sequence, event_sha256, code,
				  state->transaction_started_at, occurred_at, event_sha256);
	} else {
		length = snprintf(payload, payload_size, EVENT_FORMAT_WITH_PREVIOUS, event_id,
				  request->transaction_id, state->next_event_sequence, event_type,
				  request->correlation_id, state->event_head_sha256, occurred_at,
				  request->transaction_id, request->request_sha256,
				  request->route_sha256, status, state->next_event_sequence,
				  state->event_head_sha256, event_sha256, code,
				  state->transaction_started_at, occurred_at, event_sha256);
	}
	return length > 0 && (size_t)length < payload_size ? 0 : -ENOSPC;
}

int otafleet_ota_report_event(const struct otafleet_ota_provisioning *provisioning,
			      struct otafleet_ota_durable_state *state, const char *code)
{
	const char *headers[8];
	struct response_collector collector = {
		.output = NULL,
		.capacity = 0U,
	};
	struct http_request request = {0};
	char executor[OTAFLEET_OTA_ID_MAX * 3U];
	char transaction[OTAFLEET_OTA_ID_MAX * 3U];
	char path[512];
	char payload[2048];
	char event_id[OTAFLEET_OTA_ID_MAX];
	char event_sha256[65];
	char tenant_header[96];
	char executor_header[96];
	char correlation_header[96];
	char idempotency_header[96];
	int64_t deadline;
	int result;

	if (provisioning == NULL || state == NULL || code == NULL ||
	    state->next_event_sequence == 0U) {
		return -EINVAL;
	}
	result = prepare_pending_event(state);
	if (result != 0) {
		return result;
	}
	if (url_encode_component(provisioning->executor_id, executor, sizeof(executor)) != 0 ||
	    url_encode_component(state->active_request.transaction_id, transaction,
				 sizeof(transaction)) != 0) {
		return -EINVAL;
	}
	result = snprintf(path, sizeof(path), "/api/v2/ota-executors/%s/transactions/%s/events/%u",
			  executor, transaction, state->next_event_sequence);
	if (result < 0 || (size_t)result >= sizeof(path)) {
		return -ENOSPC;
	}
	result = build_event(state, code, event_id, payload, sizeof(payload), event_sha256);
	if (result != 0 ||
	    snprintf(tenant_header, sizeof(tenant_header), "X-Tenant-ID: %s\r\n",
		     provisioning->tenant_id) >= (int)sizeof(tenant_header) ||
	    snprintf(executor_header, sizeof(executor_header), "X-Executor-ID: %s\r\n",
		     provisioning->executor_id) >= (int)sizeof(executor_header) ||
	    snprintf(correlation_header, sizeof(correlation_header), "X-Correlation-ID: %s\r\n",
		     state->active_request.correlation_id) >= (int)sizeof(correlation_header) ||
	    snprintf(idempotency_header, sizeof(idempotency_header), "Idempotency-Key: %s\r\n",
		     event_id) >= (int)sizeof(idempotency_header)) {
		return -ENOSPC;
	}
	headers[0] = "Accept: application/json\r\n";
	headers[1] = tenant_header;
	headers[2] = executor_header;
	headers[3] = correlation_header;
	headers[4] = idempotency_header;
	headers[5] = "Connection: keep-alive\r\n";
	headers[6] = NULL;
	deadline = request_deadline_from_timeout(CONTROL_REQUEST_TIMEOUT_MS);
	request.method = HTTP_PUT;
	request.url = path;
	request.host = provisioning->control_host;
	request.port = provisioning->control_port;
	request.protocol = "HTTP/1.1";
	request.header_fields = headers;
	request.content_type_value = "application/json";
	request.payload = payload;
	request.payload_len = strlen(payload);
	request.response = ignore_response;
	request.recv_buf = http_rx_buffer;
	request.recv_buf_len = sizeof(http_rx_buffer);
	result = control_http_request(provisioning, &request, deadline, &collector);
	if (result < 0) {
		return result;
	}
	if (collector.status == 200U || collector.status == 201U || collector.status == 204U) {
		(void)snprintf(state->event_head_sha256, sizeof(state->event_head_sha256), "%s",
			       event_sha256);
		return 0;
	}
	if (collector.status == 409U) {
		/*
		 * The gateway acknowledges an exact immutable replay with 204, not
		 * 409. A conflict can mean a different request digest or event chain.
		 * Never return EALREADY: terminal callers would discard the durable
		 * transaction even though the server has not released its OTA lock.
		 * Preserve evidence until authoritative reconciliation is possible.
		 */
		return -ESTALE;
	}
	return -EPROTO;
}

static int parse_https_url(const char *url, struct https_url *parsed)
{
	const char *authority;
	const char *path;
	const char *colon = NULL;
	size_t authority_length;
	size_t host_length;
	bool has_alpha = false;

	if (strncmp(url, "https://", 8U) != 0) {
		return -EPROTONOSUPPORT;
	}
	authority = url + 8U;
	path = strchr(authority, '/');
	if (path == NULL) {
		path = authority + strlen(authority);
	}
	authority_length = (size_t)(path - authority);
	if (authority_length == 0U || authority_length >= sizeof(parsed->host) ||
	    memchr(authority, '@', authority_length) != NULL || strchr(path, '#') != NULL) {
		return -EINVAL;
	}
	for (size_t i = 0U; i < authority_length; ++i) {
		if (authority[i] == ':') {
			colon = authority + i;
		}
	}
	host_length = colon == NULL ? authority_length : (size_t)(colon - authority);
	if (host_length == 0U || host_length >= sizeof(parsed->host)) {
		return -EINVAL;
	}
	memcpy(parsed->host, authority, host_length);
	parsed->host[host_length] = '\0';
	for (size_t i = 0U; i < host_length; ++i) {
		if ((parsed->host[i] >= 'a' && parsed->host[i] <= 'z') ||
		    (parsed->host[i] >= 'A' && parsed->host[i] <= 'Z')) {
			has_alpha = true;
		}
	}
	if (!has_alpha) {
		return -EINVAL;
	}
	if (colon == NULL) {
		(void)snprintf(parsed->port, sizeof(parsed->port), "443");
	} else {
		const size_t port_length = authority_length - host_length - 1U;

		if (port_length == 0U || port_length >= sizeof(parsed->port)) {
			return -EINVAL;
		}
		memcpy(parsed->port, colon + 1, port_length);
		parsed->port[port_length] = '\0';
		for (size_t i = 0U; i < port_length; ++i) {
			if (parsed->port[i] < '0' || parsed->port[i] > '9') {
				return -EINVAL;
			}
		}
	}
	if (*path == '\0') {
		(void)snprintf(parsed->path, sizeof(parsed->path), "/");
	} else if (snprintf(parsed->path, sizeof(parsed->path), "%s", path) >=
		   (int)sizeof(parsed->path)) {
		return -ENOSPC;
	}
	return 0;
}

static int stream_artifact(struct http_response *response, enum http_final_call final_data,
			   void *user_data)
{
	struct artifact_stream *stream = user_data;
	int result;

	(void)final_data;
	stream->status = response->http_status_code;
	if (stream->status != 200U) {
		return -EPROTO;
	}
	if (response->body_frag_len > stream->expected_size - stream->received) {
		stream->error = -EFBIG;
		return stream->error;
	}
	if (response->body_frag_len == 0U) {
		return 0;
	}
	result = flash_img_buffered_write(&stream->flash, response->body_frag_start,
					  response->body_frag_len, false);
	if (result != 0) {
		stream->error = result;
		return result;
	}
	if (psa_hash_update(&stream->hash, response->body_frag_start, response->body_frag_len) !=
	    PSA_SUCCESS) {
		stream->error = -EIO;
		return stream->error;
	}
	stream->received += response->body_frag_len;
	/* A verified receive/write/hash progress point is safe to service IWDG. */
	transport_progress();
	return 0;
}

static int hex_digest(const char *hex, uint8_t output[32])
{
	for (size_t i = 0U; i < 32U; ++i) {
		unsigned int high;
		unsigned int low;
		const char a = hex[i * 2U];
		const char b = hex[i * 2U + 1U];

		high = a >= 'a' ? (unsigned int)(a - 'a' + 10) : (unsigned int)(a - '0');
		low = b >= 'a' ? (unsigned int)(b - 'a' + 10) : (unsigned int)(b - '0');
		if (high > 15U || low > 15U) {
			return -EINVAL;
		}
		output[i] = (uint8_t)((high << 4U) | low);
	}
	return 0;
}

int otafleet_ota_download_artifact(const struct otafleet_ota_provisioning *provisioning,
				   const struct otafleet_ota_artifact *artifact)
{
	static const char *headers[] = {
		"Accept: application/octet-stream\r\n",
		"Connection: close\r\n",
		NULL,
	};
	struct https_url parsed = {0};
	struct artifact_stream stream = {
		.hash = PSA_HASH_OPERATION_INIT,
	};
	struct flash_img_check flash_check;
	struct http_request request = {0};
	uint8_t expected_digest[32];
	uint8_t downloaded_digest[32];
	size_t digest_length = 0U;
	int socket_fd;
	int result;

	if (provisioning == NULL || artifact == NULL || artifact->size == 0U) {
		return -EINVAL;
	}
	result = parse_https_url(artifact->url, &parsed);
	if (result != 0 ||
	    !otafleet_ota_artifact_url_allowed(artifact->url, provisioning->artifact_host) ||
	    strcmp(parsed.port, "443") != 0 || hex_digest(artifact->sha256, expected_digest) != 0) {
		return result != 0 ? result : -EINVAL;
	}
	stream.expected_size = artifact->size;
	result = flash_img_init(&stream.flash);
	if (result != 0) {
		return result;
	}
	if (psa_hash_setup(&stream.hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
		return -EIO;
	}
	socket_fd = https_connect_with_identity(
		provisioning, parsed.host, parsed.port,
		request_deadline_from_timeout(CONTROL_REQUEST_TIMEOUT_MS),
		/* Public artifact TLS uses its own CA and hostname verification; the
		 * device identity belongs only to the inner Gateway mTLS connection.
		 * Private deployments retain their authenticated artifact connection.
		 */
		provisioning->artifact_ca_tag, provisioning->control_relay_host[0] == '\0');
	if (socket_fd < 0) {
		(void)psa_hash_abort(&stream.hash);
		return socket_fd;
	}
	request.method = HTTP_GET;
	request.url = parsed.path;
	request.host = parsed.host;
	request.port = parsed.port;
	request.protocol = "HTTP/1.1";
	request.header_fields = headers;
	request.response = stream_artifact;
	request.recv_buf = http_rx_buffer;
	request.recv_buf_len = sizeof(http_rx_buffer);
	result = http_client_req(socket_fd, &request, ARTIFACT_HTTP_TIMEOUT_MS, &stream);
	https_disconnect(socket_fd);
	if (result < 0 || stream.error != 0 || stream.status != 200U ||
	    stream.received != artifact->size) {
		(void)psa_hash_abort(&stream.hash);
		return result < 0 ? result : (stream.error != 0 ? stream.error : -EBADMSG);
	}
	result = flash_img_buffered_write(&stream.flash, NULL, 0U, true);
	if (result != 0) {
		(void)psa_hash_abort(&stream.hash);
		return result;
	}
	if (psa_hash_finish(&stream.hash, downloaded_digest, sizeof(downloaded_digest),
			    &digest_length) != PSA_SUCCESS ||
	    digest_length != 32U ||
	    memcmp(downloaded_digest, expected_digest, sizeof(expected_digest)) != 0) {
		return -EBADMSG;
	}
	flash_check.match = expected_digest;
	flash_check.clen = artifact->size;
	result = flash_img_check(&stream.flash, &flash_check, flash_img_get_upload_slot());
	return result;
}
