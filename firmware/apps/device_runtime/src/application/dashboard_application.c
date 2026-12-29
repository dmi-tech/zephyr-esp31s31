/* SPDX-License-Identifier: Apache-2.0 */
#include <http/web_app.h>
#include <dashboard/dashboard_policy.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/conn_mgr_monitor.h>
#include <zephyr/net/net_if.h>

/* A local health probe must finish within one test-boot decision window.
 * A saturated server is unhealthy; waiting for every public client's send
 * timeout would otherwise prevent MCUboot confirmation even after the
 * network and authenticated control plane have recovered.
 */
#define HEALTH_PROBE_BUDGET_MS 30000
#define HEALTH_FRESHNESS_MS    (HEALTH_PROBE_BUDGET_MS + 4000)
BUILD_ASSERT(CONFIG_HTTP_SERVER_SEND_TIMEOUT_MS > 0,
	     "Dashboard health requires bounded HTTP writes");
BUILD_ASSERT(CONFIG_HTTP_SERVER_MAX_CLIENTS >= 2 && HEALTH_PROBE_BUDGET_MS <= INT32_MAX - 4000,
	     "Dashboard health and freshness budgets must fit signed milliseconds");
BUILD_ASSERT(HEALTH_PROBE_BUDGET_MS + (CONFIG_OTAFLEET_TEST_BOOT_SOAK_SECONDS + 30) * 1000 <
		     CONFIG_OTAFLEET_TEST_BOOT_ABSOLUTE_DEADLINE_SECONDS * 1000,
	     "Dashboard probe, healthy soak and network recovery must fit test boot");

K_MUTEX_DEFINE(dashboard_health_lock);
static int64_t last_success;
static struct k_thread health_thread;
K_THREAD_STACK_DEFINE(health_stack, 3072);

static int isolate_loopback(void)
{
	struct net_in_addr address = NET_INADDR_LOOPBACK_INIT;
	struct net_if *iface = NULL;
	if (net_if_ipv4_addr_lookup(&address, &iface) == NULL || iface == NULL) {
		return -ENODEV;
	}
	/* The local health endpoint must never make external OTA L4 appear ready. */
	conn_mgr_ignore_iface(iface);
	return 0;
}

static int wait_socket(int fd, short events, int64_t deadline)
{
	int64_t now_ms = k_uptime_get();
	struct zsock_pollfd pollfd = {.fd = fd, .events = events};
	if (now_ms >= deadline) {
		return -ETIMEDOUT;
	}
	int64_t remaining = deadline - now_ms;
	int poll_timeout_ms = remaining > INT_MAX ? INT_MAX : (int)remaining;
	int result = zsock_poll(&pollfd, 1, poll_timeout_ms);
	if (result <= 0) {
		return -ETIMEDOUT;
	}
	return (pollfd.revents & events) != 0 ? 0 : -EIO;
}

static bool probe_server(void)
{
	static const char request[] =
		"GET /api/status HTTP/1.1\r\nHost: " OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS
		"\r\nConnection: close\r\n\r\n";
	struct sockaddr_in address = {.sin_family = AF_INET,
				      .sin_port = htons(CONFIG_OTAFLEET_WEB_DASHBOARD_HEALTH_PORT)};
	char response[1024];
	size_t received = 0, sent = 0;
	bool healthy = false;
	int64_t started_ms = k_uptime_get();
	int64_t deadline = started_ms > INT64_MAX - HEALTH_PROBE_BUDGET_MS
				   ? INT64_MAX
				   : started_ms + HEALTH_PROBE_BUDGET_MS;
	int fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0) {
		return false;
	}
	if (zsock_inet_pton(AF_INET, OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS,
			    &address.sin_addr) != 1) {
		goto done;
	}
	if (zsock_fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
		goto done;
	}
	int result = zsock_connect(fd, (struct sockaddr *)&address, sizeof(address));
	if (result < 0 && errno != EINPROGRESS) {
		goto done;
	}
	if (wait_socket(fd, ZSOCK_POLLOUT, deadline) != 0) {
		goto done;
	}
	int socket_error = 0;
	socklen_t error_size = sizeof(socket_error);
	if (zsock_getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) != 0 ||
	    socket_error != 0) {
		goto done;
	}
	while (sent < sizeof(request) - 1) {
		if (wait_socket(fd, ZSOCK_POLLOUT, deadline) != 0) {
			goto done;
		}
		result = zsock_send(fd, request + sent, sizeof(request) - 1 - sent, 0);
		if (result < 0 && errno == EAGAIN) {
			continue;
		}
		if (result <= 0) {
			goto done;
		}
		sent += (size_t)result;
	}
	while (received < sizeof(response) - 1) {
		if (wait_socket(fd, ZSOCK_POLLIN, deadline) != 0) {
			goto done;
		}
		result = zsock_recv(fd, response + received, sizeof(response) - 1 - received, 0);
		if (result < 0 && errno == EAGAIN) {
			continue;
		}
		if (result <= 0) {
			goto done;
		}
		received += (size_t)result;
		response[received] = 0;
		if (strncmp(response, "HTTP/1.1 200 ", 13) == 0 &&
		    strstr(response, "\r\n\r\n") != NULL &&
		    strstr(response, "\"read_only\":true") != NULL) {
			healthy = true;
			break;
		}
	}
done:
	(void)zsock_close(fd);
	return healthy;
}

static void health_worker(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		if (web_app_server_started() && probe_server()) {
			k_mutex_lock(&dashboard_health_lock, K_FOREVER);
			last_success = k_uptime_get();
			k_mutex_unlock(&dashboard_health_lock);
		}
		k_sleep(K_SECONDS(2));
	}
}

int otafleet_business_application_start(void)
{
	int result = isolate_loopback();
	if (result != 0) {
		return result;
	}
	result = web_app_start();
	if (result != 0) {
		return result;
	}
	k_thread_create(&health_thread, health_stack, K_THREAD_STACK_SIZEOF(health_stack),
			health_worker, NULL, NULL, NULL, 8, 0, K_NO_WAIT);
	return 0;
}

bool otafleet_business_application_health_vote_available(void)
{
	return true;
}

bool otafleet_business_application_is_healthy(void)
{
	k_mutex_lock(&dashboard_health_lock, K_FOREVER);
	bool healthy = dashboard_health_fresh(web_app_server_started(), k_uptime_get(),
					      last_success, HEALTH_FRESHNESS_MS);
	k_mutex_unlock(&dashboard_health_lock);
	return healthy;
}
