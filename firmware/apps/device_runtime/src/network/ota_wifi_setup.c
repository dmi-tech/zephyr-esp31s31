/* SPDX-License-Identifier: Apache-2.0 */
#include <network/ota_wifi_setup.h>
#include <ota_recovery.h>
#include <ota_watchdog.h>
#include <network/ota_socket_budget.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <mbedtls/platform_util.h>
#include <psa/internal_trusted_storage.h>
#include <psa/crypto.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/conn_mgr_monitor.h>
#include <zephyr/net/dhcpv4_server.h>
#include <zephyr/net/dns_resolve.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/sys/byteorder.h>

LOG_MODULE_REGISTER(otafleet_wifi_setup, LOG_LEVEL_INF);
BUILD_ASSERT(sizeof(struct otafleet_wifi_setup_record) == 3305);
BUILD_ASSERT(CONFIG_MAIN_STACK_SIZE >= 49152);
BUILD_ASSERT(CONFIG_NET_SOCKETS_TLS_MAX_CONTEXTS >= 3);
BUILD_ASSERT(CONFIG_ZVFS_POLL_MAX >=
		     OTAFLEET_WIFI_SETUP_POLL_MINIMUM(DNS_RESOLVER_MAX_POLL,
						      CONFIG_NET_DHCPV4_SERVER_INSTANCES),
	     "SoftAP DHCP and DNS exceed the socket-service poll budget");
BUILD_ASSERT(CONFIG_WIFI_LOG_LEVEL < LOG_LEVEL_DBG,
	     "Pinned Wi-Fi management DEBUG logs contain PSK material");
static K_MUTEX_DEFINE(setup_lock);
static struct otafleet_wifi_setup_record record;
static const struct otafleet_ota_provisioning *identity;
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback button_callback;
static struct net_mgmt_event_callback ap_callback;
static K_SEM_DEFINE(ap_event, 0, 1);
static atomic_t ap_result;
static atomic_t button_down, request_time;
static uint32_t upload_offset;
static int64_t upload_deadline;
static uint8_t upload_session[16];
static const char page[] = {
#include "wifi_setup_page.inc"
	0};

static bool text_valid(const char *text, size_t size, bool hexadecimal)
{
	size_t length = strnlen(text, size);
	if (length == 0U || length >= size) {
		return false;
	}
	for (size_t i = 0; i < length; ++i) {
		if (hexadecimal ? !((text[i] >= '0' && text[i] <= '9') ||
				    (text[i] >= 'a' && text[i] <= 'f'))
				: (text[i] < 32 || text[i] > 126)) {
			return false;
		}
	}
	for (size_t i = length; i < size; ++i) {
		if (text[i]) {
			return false;
		}
	}
	return !hexadecimal || length == 32;
}

static bool addresses(struct in_addr *address, struct in_addr *mask, struct in_addr *pool)
{
	if (!text_valid(record.address, 16, false) || !text_valid(record.netmask, 16, false) ||
	    !text_valid(record.pool, 16, false) ||
	    zsock_inet_pton(AF_INET, record.address, address) != 1 ||
	    zsock_inet_pton(AF_INET, record.netmask, mask) != 1 ||
	    zsock_inet_pton(AF_INET, record.pool, pool) != 1) {
		return false;
	}
	uint32_t a = ntohl(address->s_addr), m = ntohl(mask->s_addr), p = ntohl(pool->s_addr);
	uint32_t hosts = ~m;
	/* RFC1918 only; contiguous mask; no host/broadcast collision or pool wrap. */
	bool private = (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8;
	return private && hosts >= 7 && hosts <= 65535 && !(hosts & (hosts + 1)) && (a & hosts) &&
	       (a & hosts) != hosts && (p & m) == (a & m) && (p & hosts) &&
	       (p & hosts) + CONFIG_NET_DHCPV4_SERVER_ADDR_COUNT <= hosts &&
	       !(a >= p && a < p + CONFIG_NET_DHCPV4_SERVER_ADDR_COUNT);
}

static bool record_valid(void)
{
	struct in_addr a, m, p;
	return identity && !memcmp(record.magic, "EFAP0001", 8) &&
	       !memcmp(record.tenant, identity->tenant_id, sizeof(record.tenant)) &&
	       !memcmp(record.executor, identity->executor_id, sizeof(record.executor)) &&
	       text_valid(record.ssid, 33, false) &&
	       otafleet_wifi_setup_password_valid(record.password) &&
	       otafleet_wifi_setup_code_valid(record.code) &&
	       memcmp(record.password, record.code, 32) && sys_get_be16(record.cert_size) > 0 &&
	       sys_get_be16(record.cert_size) <= sizeof(record.cert) &&
	       sys_get_be16(record.key_size) > 0 &&
	       sys_get_be16(record.key_size) <= sizeof(record.key) && addresses(&a, &m, &p);
}

int otafleet_wifi_setup_upload(uint32_t offset, const uint8_t session[16], const uint8_t *data,
			       size_t length, uint32_t *next_offset)
{
	int result = -EINVAL;
	if (identity == NULL || session == NULL || data == NULL || next_offset == NULL ||
	    length == 0U || length > 192U || offset > sizeof(record) ||
	    length > sizeof(record) - offset) {
		return -EINVAL;
	}
	if (k_mutex_lock(&setup_lock, K_NO_WAIT) != 0) {
		return -EBUSY;
	}
	if (offset == 0) {
		mbedtls_platform_zeroize(&record, sizeof(record));
		upload_offset = 0;
		int64_t started_ms = k_uptime_get();
		if (started_ms > INT64_MAX - INT64_C(60000)) {
			result = -EOVERFLOW;
			goto out;
		}
		upload_deadline = started_ms + INT64_C(60000);
		memcpy(upload_session, session, sizeof(upload_session));
	}
	if (k_uptime_get() > upload_deadline || offset != upload_offset ||
	    memcmp(session, upload_session, sizeof(upload_session)) != 0) {
		goto out;
	}
	memcpy((uint8_t *)&record + offset, data, length);
	upload_offset += length;
	if (upload_offset == sizeof(record)) {
		if (!record_valid()) {
			goto out;
		}
		if (psa_its_set(OTAFLEET_WIFI_SETUP_UID, sizeof(record), &record, 0) !=
		    PSA_SUCCESS) {
			result = -EIO;
			goto out;
		}
	}
	*next_offset = upload_offset;
	result = 0;
out:
	if (result != 0 || upload_offset == sizeof(record)) {
		mbedtls_platform_zeroize(&record, sizeof(record));
		upload_offset = 0;
		upload_deadline = 0;
	}
	k_mutex_unlock(&setup_lock);
	return result;
}

static void button_event(const struct device *device, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(device);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	/* atomic_val_t is signed on this target. A 31-bit modulo clock keeps
	 * a three-second press and a 30-second request age representable.
	 */
	uint32_t now = k_uptime_get_32() & UINT32_C(0x7fffffff);
	if (now == 0U) {
		now = 1U;
	}
	if (gpio_pin_get_dt(&button) > 0) {
		atomic_set(&button_down, (atomic_val_t)now);
	} else {
		atomic_val_t previous = atomic_set(&button_down, 0);
		if (previous > 0) {
			uint32_t start = (uint32_t)previous;
			uint32_t held_ms = (now - start) & UINT32_C(0x7fffffff);
			if (held_ms >= 3000U) {
				atomic_set(&request_time, (atomic_val_t)now);
			}
		}
	}
}

static void ap_status(struct net_mgmt_event_callback *callback, uint64_t event,
		      struct net_if *iface)
{
	if (event != NET_EVENT_WIFI_AP_ENABLE_RESULT || iface != net_if_get_wifi_sap()) {
		return;
	}
	const struct wifi_status *status = callback->info;
	atomic_set(&ap_result,
		   status != NULL && status->status == WIFI_STATUS_AP_SUCCESS ? 0 : -EIO);
	k_sem_give(&ap_event);
}

void otafleet_wifi_setup_init(const struct otafleet_ota_provisioning *provisioning)
{
	struct net_if *ap = net_if_get_wifi_sap(), *sta = net_if_get_wifi_sta();
	if (provisioning == NULL || ap == NULL || sta == NULL || ap == sta) {
		return;
	}
	/* Must precede AP address assignment: L4 connectivity is aggregated. */
	conn_mgr_ignore_iface(ap);
	if (provisioning->tls_ca_tag == OTAFLEET_WIFI_SETUP_TAG ||
	    provisioning->tls_identity_tag == OTAFLEET_WIFI_SETUP_TAG ||
	    provisioning->recovery_ca_tag == OTAFLEET_WIFI_SETUP_TAG ||
	    provisioning->recovery_identity_tag == OTAFLEET_WIFI_SETUP_TAG ||
	    !gpio_is_ready_dt(&button) || gpio_pin_configure_dt(&button, GPIO_INPUT)) {
		return;
	}
	gpio_init_callback(&button_callback, button_event, BIT(button.pin));
	if (gpio_add_callback(button.port, &button_callback) ||
	    gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_BOTH)) {
		return;
	}
	net_mgmt_init_event_callback(&ap_callback, ap_status, NET_EVENT_WIFI_AP_ENABLE_RESULT);
	net_mgmt_add_event_callback(&ap_callback);
	identity = provisioning;
}

static int credential(enum tls_credential_type type, const uint8_t *data, size_t length)
{
	uint8_t old[1536];
	size_t size = sizeof(old);
	int result = tls_credential_get(OTAFLEET_WIFI_SETUP_TAG, type, old, &size);
	bool same = (result == 0) && (size == length) && (memcmp(old, data, length) == 0);
	mbedtls_platform_zeroize(old, sizeof(old));
	if (same) {
		return 0;
	}
	if (result != 0 && result != -ENOENT && result != -EFBIG) {
		return result;
	}
	if (result != -ENOENT) {
		result = tls_credential_delete(OTAFLEET_WIFI_SETUP_TAG, type);
		if (result != 0) {
			return result;
		}
	}
	return tls_credential_add(OTAFLEET_WIFI_SETUP_TAG, type, data, length);
}

static int listener_open(struct net_if *ap, struct in_addr address)
{
	int listener = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TLS_1_2);
	const sec_tag_t tag = OTAFLEET_WIFI_SETUP_TAG;
	const int verify = TLS_PEER_VERIFY_NONE;
	struct net_ifreq iface = {0};
	struct sockaddr_in local = {
		.sin_family = AF_INET, .sin_port = htons(443), .sin_addr = address};
	if (listener < 0) {
		return -errno;
	}
	if (net_if_get_name(ap, iface.ifr_name, sizeof(iface.ifr_name)) < 0 ||
	    zsock_setsockopt(listener, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) ||
	    zsock_setsockopt(listener, SOL_TLS, TLS_SEC_TAG_LIST, &tag, sizeof(tag)) ||
	    zsock_setsockopt(listener, SOL_TLS, TLS_PEER_VERIFY, &verify, sizeof(verify)) ||
	    zsock_bind(listener, (struct sockaddr *)&local, sizeof(local)) ||
	    zsock_listen(listener, 1)) {
		int result = -errno;
		zsock_close(listener);
		return result ? result : -EIO;
	}
	return listener;
}

static int send_bytes(int client, const char *data, size_t size, int64_t deadline)
{
	while (size > 0U && k_uptime_get() < deadline) {
		int result = zsock_send(client, data, size, ZSOCK_MSG_DONTWAIT);
		if (result > 0) {
			size_t sent = (size_t)result;
			if (sent > size) {
				return -EIO;
			}
			data += sent;
			size -= sent;
		} else if (result == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
			return -EIO;
		} else {
			k_sleep(K_MSEC(20));
		}
		(void)otafleet_ota_watchdog_feed();
	}
	return size > 0U ? -ETIMEDOUT : 0;
}

static int response_header(int client, int code, size_t length, int64_t deadline)
{
	char header[640];
	if (length > UINT_MAX) {
		return -EOVERFLOW;
	}
	int size =
		snprintf(header, sizeof(header),
			 "HTTP/1.1 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
			 "Content-Length: %u\r\nConnection: close\r\nCache-Control: no-store\r\n"
			 "Referrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
			 "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
			 "form-action 'self'; frame-ancestors 'none'; base-uri 'none'\r\n\r\n",
			 code,
			 code == 200   ? "OK"
			 : code == 202 ? "Accepted"
				       : "Request Rejected",
			 (unsigned int)length);
	if (size < 0 || (size_t)size >= sizeof(header)) {
		return -EOVERFLOW;
	}
	return send_bytes(client, header, (size_t)size, deadline);
}

/* No keep-alive/pipelining or permissive general HTTP routing. */
static bool serve(int client, const char nonce[65], int64_t deadline)
{
	char request[2049] = {0};
	size_t used = 0, body_length = 0;
	char *body = NULL;
	bool post = false;
	struct otafleet_wifi_setup_form form = {0};
	int status = 400;
	const char *message =
		"<!doctype html><meta name=viewport content=width=device-width><p>Request "
		"rejected. Check the device setup code and reload the setup page.</p>";
	bool staged = false;
	while (k_uptime_get() < deadline && used < sizeof(request) - 1) {
		size_t available = sizeof(request) - 1U - used;
		int count = zsock_recv(client, request + used, sizeof(request) - 1 - used,
				       ZSOCK_MSG_DONTWAIT);
		(void)otafleet_ota_watchdog_feed();
		if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			k_sleep(K_MSEC(20));
			continue;
		}
		if (count <= 0 || (size_t)count > available ||
		    memchr(request + used, 0, (size_t)count) != NULL) {
			goto out;
		}
		used += (size_t)count;
		request[used] = 0;
		if (body == NULL) {
			char *end = strstr(request, "\r\n\r\n");
			if (end == NULL) {
				continue;
			}
			body = end + 4;
			*end = 0;
			if (otafleet_wifi_setup_parse_headers(request, record.address, &post,
							      &body_length)) {
				goto out;
			}
		}
		size_t received = used - (size_t)(body - request);
		if (received > body_length) {
			goto out;
		}
		if (received < body_length) {
			continue;
		}
		if (!post) {
			const char *marker = strstr(page, "<!--FORM_STATE-->");
			char state[560];
			struct otafleet_wifi_profile active = {0};
			uint32_t revision, phase;
			const char *code_input = otafleet_wifi_setup_code_input(record.code);
			if (marker == NULL || code_input == NULL ||
			    otafleet_wifi_runtime_status(&revision, &phase, &active)) {
				goto out;
			}
			int state_written =
				snprintf(state, sizeof(state),
					 "<input type=hidden name=nonce value=\"%s\">"
					 "<input type=hidden name=revision value=\"%u\">%s",
					 nonce, revision, code_input);
			if (state_written <= 0 || (size_t)state_written >= sizeof(state)) {
				goto out;
			}
			size_t state_length = (size_t)state_written;
			size_t prefix = (size_t)(marker - page);
			size_t suffix = strlen(marker + 17);
			if (prefix > SIZE_MAX - state_length ||
			    prefix + state_length > SIZE_MAX - suffix) {
				goto out;
			}
			if (response_header(client, 200, prefix + state_length + suffix,
					    deadline) == 0 &&
			    send_bytes(client, page, prefix, deadline) == 0 &&
			    send_bytes(client, state, state_length, deadline) == 0) {
				(void)send_bytes(client, marker + 17, suffix, deadline);
			}
			goto clean;
		}
		if (otafleet_wifi_setup_parse_form(body, &form) ||
		    !otafleet_wifi_setup_equal(form.code, record.code, sizeof(form.code)) ||
		    !otafleet_wifi_setup_equal(form.nonce, nonce, 64)) {
			status = 403;
			goto out;
		}
		if (otafleet_wifi_runtime_stage(&form.profile, form.revision)) {
			status = 409;
			goto out;
		}
		staged = true;
		status = 202;
		message = "<!doctype html><meta name=viewport "
			  "content=width=device-width><h1>Settings saved for testing</h1><p>The "
			  "setup network will close. Reconnect your phone to your usual Wi-Fi. The "
			  "board will restart and test authenticated OTAFleet connectivity. It "
			  "restores the previous Wi-Fi if the test fails. Check the device status "
			  "in Web Console; this page does not confirm success.</p>";
		goto out;
	}
out:
	if (response_header(client, status, strlen(message), deadline) == 0) {
		(void)send_bytes(client, message, strlen(message), deadline);
	}
clean:
	mbedtls_platform_zeroize(&form, sizeof(form));
	mbedtls_platform_zeroize(request, sizeof(request));
	return staged;
}

void otafleet_wifi_setup_service(bool idle)
{
	/* Expired partial uploads never remain staged in RAM indefinitely. */
	if (k_mutex_lock(&setup_lock, K_NO_WAIT) == 0) {
		if (upload_deadline != 0 && k_uptime_get() > upload_deadline) {
			mbedtls_platform_zeroize(&record, sizeof(record));
			mbedtls_platform_zeroize(upload_session, sizeof(upload_session));
			upload_offset = 0;
			upload_deadline = 0;
		}
		k_mutex_unlock(&setup_lock);
	}
	atomic_val_t requested_value = atomic_set(&request_time, 0);
	if (requested_value <= 0) {
		return;
	}
	uint32_t requested = (uint32_t)requested_value;
	uint32_t now = k_uptime_get_32() & UINT32_C(0x7fffffff);
	if (now == 0U) {
		now = 1U;
	}
	uint32_t age_ms = (now - requested) & UINT32_C(0x7fffffff);
	if (identity == NULL || !idle || !boot_is_img_confirmed() ||
	    otafleet_wifi_runtime_pending() || age_ms > 30000U ||
	    k_mutex_lock(&setup_lock, K_NO_WAIT) != 0) {
		return;
	}
	struct net_if *ap = net_if_get_wifi_sap(), *sta = net_if_get_wifi_sta();
	struct in_addr address, mask, pool;
	size_t loaded = 0;
	int listener = -1, result = -EINVAL;
	bool address_added = false, ap_requested = false, dhcp_started = false, tls_locked = false;
	bool interface_started = false;
	char nonce[65] = {0};
	uint8_t random[32];
	upload_offset = 0;
	upload_deadline = 0;
	if (ap == NULL || sta == NULL || ap == sta ||
	    psa_its_get(OTAFLEET_WIFI_SETUP_UID, 0, sizeof(record), &record, &loaded) !=
		    PSA_SUCCESS ||
	    loaded != sizeof(record) || !record_valid() || !addresses(&address, &mask, &pool)) {
		goto clean;
	}
	const struct in_addr *station = net_if_ipv4_get_global_addr(sta, NET_ADDR_PREFERRED);
	if (station && ((station->s_addr & mask.s_addr) == (address.s_addr & mask.s_addr) ||
			net_if_ipv4_addr_mask_cmp(sta, &address))) {
		result = -EADDRINUSE;
		goto clean;
	}
	if (psa_generate_random(random, sizeof(random)) != PSA_SUCCESS) {
		goto clean;
	}
	static const char hex_digits[] = "0123456789abcdef";
	for (size_t i = 0; i < sizeof(random); ++i) {
		nonce[2U * i] = hex_digits[random[i] >> 4U];
		nonce[2U * i + 1U] = hex_digits[random[i] & 0x0FU];
	}
	if (otafleet_ota_tls_lock_timeout(1000) != 0) {
		result = -EBUSY;
		goto clean;
	}
	tls_locked = true;
	result = credential(TLS_CREDENTIAL_PUBLIC_CERTIFICATE, record.cert,
			    sys_get_be16(record.cert_size));
	if (result != 0) {
		goto clean;
	}
	result = credential(TLS_CREDENTIAL_PRIVATE_KEY, record.key, sys_get_be16(record.key_size));
	if (result != 0) {
		goto clean;
	}
	conn_mgr_ignore_iface(ap);
	if (net_if_ipv4_get_global_addr(ap, NET_ADDR_PREFERRED) != NULL) {
		result = -EBUSY;
		goto clean;
	}
	result = net_if_up(ap);
	if (result != 0 && result != -EALREADY) {
		goto clean;
	}
	interface_started = true;
	address_added = net_if_ipv4_addr_add(ap, &address, NET_ADDR_MANUAL, 0) != NULL;
	if (!address_added || !net_if_ipv4_set_netmask_by_addr(ap, &address, &mask)) {
		result = -EADDRNOTAVAIL;
		goto clean;
	}
	size_t ssid_length = strnlen(record.ssid, sizeof(record.ssid));
	size_t psk_length = strnlen(record.password, sizeof(record.password));
	if (ssid_length == 0U || ssid_length >= sizeof(record.ssid) || ssid_length > UINT8_MAX ||
	    psk_length >= sizeof(record.password) || psk_length > UINT8_MAX) {
		result = -EINVAL;
		goto clean;
	}
	struct wifi_connect_req_params params = {
		.ssid = (const uint8_t *)record.ssid,
		.ssid_length = (uint8_t)ssid_length,
		.psk = (const uint8_t *)record.password,
		.psk_length = (uint8_t)psk_length,
		.security = WIFI_SECURITY_TYPE_PSK,
		.channel = WIFI_CHANNEL_ANY,
		.band = WIFI_FREQ_BAND_2_4_GHZ,
		.mfp = WIFI_MFP_OPTIONAL,
	};
	k_sem_reset(&ap_event);
	atomic_set(&ap_result, -EINPROGRESS);
	int64_t started_ms = k_uptime_get();
	if (started_ms > INT64_MAX - INT64_C(180000)) {
		result = -EOVERFLOW;
		goto clean;
	}
	int64_t deadline = started_ms + INT64_C(180000);
	/* Clean up even if a driver changes mode and then reports a startup error. */
	ap_requested = true;
	result = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, ap, &params, sizeof(params));
	if (result != 0) {
		goto clean;
	}
	result = k_sem_take(&ap_event, K_SECONDS(10));
	(void)otafleet_ota_watchdog_feed();
	if (result != 0) {
		goto clean;
	}
	result = atomic_get(&ap_result);
	if (result != 0) {
		goto clean;
	}
	result = net_dhcpv4_server_start(ap, &pool);
	if (result != 0) {
		goto clean;
	}
	dhcp_started = true;
	listener = listener_open(ap, address);
	if (listener < 0) {
		result = listener;
		goto clean;
	}
	LOG_INF("Local HTTPS Wi-Fi setup ready within bounded activation window");
	for (unsigned int attempts = 0;
	     attempts < 12U && k_uptime_get() < deadline - INT64_C(18000);) {
		struct zsock_pollfd event = {.fd = listener, .events = ZSOCK_POLLIN};
		(void)otafleet_ota_watchdog_feed();
		if (zsock_poll(&event, 1, 250) <= 0 || (event.revents & ZSOCK_POLLIN) == 0) {
			continue;
		}
		++attempts;
		/* Pinned Zephyr bounds server handshake by TLS_CONNECT_TIMEOUT (10s). */
		int client = zsock_accept(listener, NULL, NULL);
		(void)otafleet_ota_watchdog_feed();
		if (client < 0) {
			continue;
		}
		int64_t accepted_ms = k_uptime_get();
		bool staged = false;
		if (accepted_ms < deadline) {
			int64_t client_deadline = deadline;
			if (deadline - accepted_ms > INT64_C(8000)) {
				client_deadline = accepted_ms + INT64_C(8000);
			}
			staged = serve(client, nonce, client_deadline);
		}
		(void)zsock_close(client);
		if (staged) {
			break;
		}
	}
	result = 0;
clean:
	if (listener >= 0) {
		(void)zsock_close(listener);
	}
	if (dhcp_started) {
		(void)net_dhcpv4_server_stop(ap);
	}
	if (ap_requested) {
		int stop = net_mgmt(NET_REQUEST_WIFI_AP_DISABLE, ap, NULL, 0);
		if (stop != 0) {
			LOG_ERR("Setup radio disable failed: %d; HTTPS listener is closed", stop);
			result = stop;
		}
	}
	if (address_added) {
		(void)net_if_ipv4_addr_rm(ap, &address);
	}
	if (interface_started) {
		(void)net_if_down(ap);
	}
	if (tls_locked) {
		otafleet_ota_tls_unlock();
	}
	mbedtls_platform_zeroize(&record, sizeof(record));
	mbedtls_platform_zeroize(random, sizeof(random));
	mbedtls_platform_zeroize(nonce, sizeof(nonce));
	k_mutex_unlock(&setup_lock);
	atomic_set(&request_time, 0);
	LOG_INF("Local Wi-Fi setup closed: %d", result);
}
