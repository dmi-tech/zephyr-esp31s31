/* SPDX-License-Identifier: Apache-2.0 */
#include <http/web_app.h>
#include <dashboard/dashboard_policy.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>
static char dashboard_version[32] = "unavailable";

#if defined(CONFIG_WIFI)
#include <network/wifi_manager.h>
#include <zephyr/net/wifi_mgmt.h>
#endif

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/websocket.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(web_app, LOG_LEVEL_INF);
static atomic_t web_server_started;

#define WEB_HTTP_PORT           CONFIG_OTAFLEET_WEB_DASHBOARD_PORT
#define WEB_PUBLIC_HTTP_CLIENTS (CONFIG_HTTP_SERVER_MAX_CLIENTS - 1)
#define WEB_WS_PONG_TIMEOUT_MS  1000
BUILD_ASSERT(CONFIG_HTTP_SERVER_MAX_CLIENTS >= 2,
	     "Dashboard requires one reserved private health client");
BUILD_ASSERT(CONFIG_OTAFLEET_WEB_DASHBOARD_PORT != CONFIG_OTAFLEET_WEB_DASHBOARD_HEALTH_PORT,
	     "Public and private dashboard ports must differ");
#define WEB_SERVER_BACKLOG     12
#define WEB_STARTUP_STACK_SIZE 4096
#define WEB_STARTUP_PRIORITY   7
#define WEB_WS_MAX_CLIENTS     2
#define WEB_WS_STACK_SIZE      2048
#define WEB_WS_PRIORITY        8
#define WEB_WS_RX_BUFFER_SIZE  384
#define WEB_WIFI_JSON_SIZE     4096

static const uint8_t index_html_gz[] = {
#include "web_index_html_gz.inc"
};

static const uint8_t app_js_gz[] = {
#include "web_app_js_gz.inc"
};

static const uint8_t app_css_gz[] = {
#include "web_app_css_gz.inc"
};

static const uint8_t json_read_only[] =
	"{\"status\":\"error\",\"code\":\"read_only\","
	"\"message\":\"Use protected Wi-Fi setup or OTAFleet Console\"}";
static const char json_unavailable[] =
	"{\"available\":false,\"status\":\"unavailable\",\"data\":[],\"timestamps\":[]}";

static void response_json(struct http_response_ctx *response, enum http_status status,
			  const uint8_t *body, size_t body_len)
{
	response->status = status;
	response->body = body;
	response->body_len = body_len;
	response->final_chunk = true;
}

static int unavailable_handler(struct http_client_ctx *client, enum http_transaction_status status,
			       const struct http_request_ctx *request,
			       struct http_response_ctx *response, void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_TRANSACTION_ABORTED) {
		response_json(response, HTTP_503_SERVICE_UNAVAILABLE,
			      (const uint8_t *)json_unavailable, sizeof(json_unavailable) - 1U);
	}
	return 0;
}

static int read_only_config_handler(struct http_client_ctx *client,
				    enum http_transaction_status status,
				    const struct http_request_ctx *request,
				    struct http_response_ctx *response, void *user_data)
{
	if (!dashboard_request_allowed(client->method == HTTP_GET ? "GET" : "WRITE")) {
		if (status != HTTP_SERVER_TRANSACTION_ABORTED) {
			response_json(response, HTTP_403_FORBIDDEN, json_read_only,
				      sizeof(json_read_only) - 1U);
		}
		return 0;
	}
	return unavailable_handler(client, status, request, response, user_data);
}

static int wifi_connect_handler(struct http_client_ctx *client, enum http_transaction_status status,
				const struct http_request_ctx *request,
				struct http_response_ctx *response, void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_TRANSACTION_ABORTED) {
		response_json(response, HTTP_403_FORBIDDEN, json_read_only,
			      sizeof(json_read_only) - 1U);
	}
	return 0;
}

static int ack_handler(struct http_client_ctx *client, enum http_transaction_status status,
		       const struct http_request_ctx *request, struct http_response_ctx *response,
		       void *user_data)
{
	ARG_UNUSED(client);
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);

	if (status != HTTP_SERVER_TRANSACTION_ABORTED) {
		response_json(response, HTTP_403_FORBIDDEN, json_read_only,
			      sizeof(json_read_only) - 1U);
	}
	return 0;
}

static uint8_t status_response_buffer[768];

static int status_handler(struct http_client_ctx *client, enum http_transaction_status status,
			  const struct http_request_ctx *request,
			  struct http_response_ctx *response, void *user_data)
{
	char sta_ip[NET_IPV4_ADDR_LEN];
	ARG_UNUSED(client);
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	wifi_manager_get_sta_ipv4(sta_ip, sizeof(sta_ip));
	int length = dashboard_status_json((char *)status_response_buffer,
					   sizeof(status_response_buffer), CONFIG_BOARD_TARGET,
					   k_uptime_get(), wifi_manager_is_sta_connected(), sta_ip);
	if (length < 0) {
		return length;
	}
	/* The version is formatted solely from the authenticated MCUboot header. */
	int added = snprintf((char *)status_response_buffer + length - 1,
			     sizeof(status_response_buffer) - (size_t)length + 1,
			     ",\"firmware_version\":\"%s\"}", dashboard_version);
	if (added < 0 || (size_t)added >= sizeof(status_response_buffer) - (size_t)length + 1) {
		return -ENOSPC;
	}
	length = length - 1 + added;
	response_json(response, HTTP_200_OK, status_response_buffer, (size_t)length);
	return 0;
}

static struct http_resource_detail_static index_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_STATIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_encoding = "gzip",
			.content_type = "text/html",
		},
	.static_data = index_html_gz,
	.static_data_len = sizeof(index_html_gz),
};

static struct http_resource_detail_static app_js_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_STATIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_encoding = "gzip",
			.content_type = "application/javascript",
		},
	.static_data = app_js_gz,
	.static_data_len = sizeof(app_js_gz),
};

static struct http_resource_detail_static app_css_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_STATIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_encoding = "gzip",
			.content_type = "text/css",
		},
	.static_data = app_css_gz,
	.static_data_len = sizeof(app_css_gz),
};

static struct http_resource_detail_dynamic gateway_config_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_type = "application/json",
		},
	.cb = unavailable_handler,
};

static struct http_resource_detail_dynamic device_config_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET) | BIT(HTTP_PUT),
			.content_type = "application/json",
		},
	.cb = read_only_config_handler,
};

static struct http_resource_detail_dynamic topology_config_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET) | BIT(HTTP_PUT),
			.content_type = "application/json",
		},
	.cb = read_only_config_handler,
};

static struct http_resource_detail_dynamic wifi_connect_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_POST),
			.content_type = "application/json",
		},
	.cb = wifi_connect_handler,
};

static struct http_resource_detail_dynamic ack_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_POST) | BIT(HTTP_PUT),
			.content_type = "application/json",
		},
	.cb = ack_handler,
};

static struct http_resource_detail_dynamic status_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_type = "application/json",
		},
	.cb = status_handler,
};

enum websocket_kind {
	WEBSOCKET_WIFI,
	WEBSOCKET_TEMPERATURE,
	WEBSOCKET_HUMIDITY,
	WEBSOCKET_DEVICE_SETTINGS,
	WEBSOCKET_DASHBOARD_TOPOLOGY,
	WEBSOCKET_MAGNETOMETER,
	WEBSOCKET_SERVO,
};

struct websocket_client {
	int socket;
	enum websocket_kind kind;
	bool active;
	bool thread_started;
};

struct websocket_resource_context {
	enum websocket_kind kind;
};

static struct websocket_client websocket_clients[WEB_WS_MAX_CLIENTS];
static struct k_thread websocket_threads[WEB_WS_MAX_CLIENTS];
K_THREAD_STACK_ARRAY_DEFINE(websocket_stacks, WEB_WS_MAX_CLIENTS, WEB_WS_STACK_SIZE);
K_MUTEX_DEFINE(websocket_clients_lock);
K_MUTEX_DEFINE(wifi_response_lock);
static char wifi_scan_response[WEB_WIFI_JSON_SIZE];

static const char *websocket_kind_name(enum websocket_kind kind)
{
	switch (kind) {
	case WEBSOCKET_WIFI:
		return "wifi";
	case WEBSOCKET_TEMPERATURE:
		return "temperature";
	case WEBSOCKET_HUMIDITY:
		return "humidity";
	case WEBSOCKET_DEVICE_SETTINGS:
		return "device-settings";
	case WEBSOCKET_DASHBOARD_TOPOLOGY:
		return "dashboard";
	case WEBSOCKET_MAGNETOMETER:
		return "magnetometer";
	case WEBSOCKET_SERVO:
		return "servo";
	default:
		return "unknown";
	}
}

static int websocket_send_text(int socket, const char *text, size_t length)
{
	return websocket_send_msg(socket, (const uint8_t *)text, length, WEBSOCKET_OPCODE_DATA_TEXT,
				  false, true, 5000);
}

static int websocket_receive(int socket, uint8_t *buffer, size_t buffer_size,
			     uint32_t *message_type, int32_t timeout_ms)
{
	uint64_t remaining = 0U;
	int received;

	received = websocket_recv_msg(socket, buffer, buffer_size - 1U, message_type, &remaining,
				      timeout_ms);
	if (received >= 0) {
		buffer[received] = '\0';
	}
	return received;
}

static bool websocket_connection_alive(struct websocket_client *client)
{
	uint8_t buffer[32];
	uint32_t message_type = 0U;
	int received = websocket_receive(client->socket, buffer, sizeof(buffer), &message_type, 0);

	if (received == -EAGAIN) {
		return true;
	}
	if (received < 0 || (message_type & WEBSOCKET_FLAG_CLOSE) != 0U) {
		return false;
	}
	if ((message_type & WEBSOCKET_FLAG_PING) != 0U) {
		return websocket_send_msg(client->socket, buffer, (size_t)received,
					  WEBSOCKET_OPCODE_PONG, false, true,
					  WEB_WS_PONG_TIMEOUT_MS) >= 0;
	}
	return true;
}

static int build_dashboard_json(char *buffer, size_t buffer_size)
{
	char ip[NET_IPV4_ADDR_LEN];
	wifi_manager_get_sta_ipv4(ip, sizeof(ip));
	int length = snprintf(
		buffer, buffer_size,
		"{\"cpu\":{\"status\":\"Metrics unavailable\",\"available\":false,"
		"\"model\":\"%s\",\"uptime_ms\":%" PRId64 "},"
		"\"ram\":{\"status\":\"Metrics unavailable\",\"available\":false},"
		"\"temperature_humidity\":{\"status\":\"Unavailable\",\"available\":false},"
		"\"bus_traffic\":{\"status\":\"Unavailable\",\"available\":false},"
		"\"left_channels\":[],\"transports\":[{\"type\":\"WiFi\","
		"\"ipAddress\":\"%s\"}]}",
		CONFIG_BOARD_TARGET, k_uptime_get(), ip);
	return length < 0 || (size_t)length >= buffer_size ? -ENOSPC : length;
}

static int send_unavailable_sensor_message(struct websocket_client *client)
{
	return websocket_send_text(client->socket, json_unavailable, sizeof(json_unavailable) - 1U);
}

static void websocket_wifi_loop(struct websocket_client *client)
{
	uint8_t request[128];

	while (true) {
		uint32_t message_type = 0U;
		int received = websocket_receive(client->socket, request, sizeof(request),
						 &message_type, 30000);

		if (received == -EAGAIN) {
			continue;
		}
		if (received < 0 || (message_type & WEBSOCKET_FLAG_CLOSE) != 0U) {
			break;
		}
		if ((message_type & WEBSOCKET_FLAG_PING) != 0U) {
			if (websocket_send_msg(client->socket, request, (size_t)received,
					       WEBSOCKET_OPCODE_PONG, false, true,
					       WEB_WS_PONG_TIMEOUT_MS) < 0) {
				break;
			}
			continue;
		}
		if ((message_type & WEBSOCKET_FLAG_TEXT) == 0U ||
		    strstr((char *)request, "scan") == NULL) {
			continue;
		}

		k_mutex_lock(&wifi_response_lock, K_FOREVER);
#if defined(CONFIG_WIFI)
		int length = wifi_manager_scan_json(wifi_scan_response, sizeof(wifi_scan_response));
#else
		int length = snprintf(wifi_scan_response, sizeof(wifi_scan_response),
				      "{\"wifi\":[],\"status\":\"error\",\"code\":-38}");
#endif
		if (length < 0) {
			length = snprintf(wifi_scan_response, sizeof(wifi_scan_response),
					  "{\"wifi\":[],\"status\":\"error\","
					  "\"code\":%d}",
					  length);
		}

		int ret = websocket_send_text(client->socket, wifi_scan_response,
					      length > 0 ? (size_t)length : 0U);
		k_mutex_unlock(&wifi_response_lock);
		if (ret < 0) {
			break;
		}
	}
}

static void websocket_periodic_loop(struct websocket_client *client)
{
	char message[1200];

	while (true) {
		int length;
		int ret;
		int delay_ms = 1000;

		switch (client->kind) {
		case WEBSOCKET_TEMPERATURE:
			ret = send_unavailable_sensor_message(client);
			break;
		case WEBSOCKET_HUMIDITY:
			ret = send_unavailable_sensor_message(client);
			break;
		case WEBSOCKET_DASHBOARD_TOPOLOGY:
			length = build_dashboard_json(message, sizeof(message));
			ret = length < 0 ? length
					 : websocket_send_text(client->socket, message,
							       (size_t)length);
			break;
		case WEBSOCKET_MAGNETOMETER:
			ret = websocket_send_text(client->socket, json_unavailable,
						  sizeof(json_unavailable) - 1U);
			break;
		default:
			return;
		}

		if (ret < 0) {
			break;
		}
		k_msleep(delay_ms);
		if (!websocket_connection_alive(client)) {
			break;
		}
	}
}

static void websocket_command_loop(struct websocket_client *client)
{
	uint8_t request[WEB_WS_RX_BUFFER_SIZE];

	while (true) {
		uint32_t message_type = 0U;
		int received = websocket_receive(client->socket, request, sizeof(request),
						 &message_type, 30000);
		const char *response_text;
		size_t response_len;

		if (received == -EAGAIN) {
			continue;
		}
		if (received < 0 || (message_type & WEBSOCKET_FLAG_CLOSE) != 0U) {
			break;
		}
		if ((message_type & WEBSOCKET_FLAG_PING) != 0U) {
			if (websocket_send_msg(client->socket, request, (size_t)received,
					       WEBSOCKET_OPCODE_PONG, false, true,
					       WEB_WS_PONG_TIMEOUT_MS) < 0) {
				break;
			}
			continue;
		}
		if ((message_type & WEBSOCKET_FLAG_TEXT) == 0U) {
			continue;
		}

		response_text = (const char *)json_read_only;
		response_len = sizeof(json_read_only) - 1U;

		if (websocket_send_text(client->socket, response_text, response_len) < 0) {
			break;
		}
	}
}

static void websocket_worker(void *argument1, void *argument2, void *argument3)
{
	struct websocket_client *client = argument1;
	int socket = client->socket;

	ARG_UNUSED(argument2);
	ARG_UNUSED(argument3);

	LOG_INF("WebSocket %s connected", websocket_kind_name(client->kind));

	if (client->kind == WEBSOCKET_WIFI) {
		websocket_wifi_loop(client);
	} else if (client->kind == WEBSOCKET_DEVICE_SETTINGS || client->kind == WEBSOCKET_SERVO) {
		websocket_command_loop(client);
	} else {
		websocket_periodic_loop(client);
	}

	(void)websocket_unregister(socket);

	k_mutex_lock(&websocket_clients_lock, K_FOREVER);
	client->socket = -1;
	client->active = false;
	k_mutex_unlock(&websocket_clients_lock);

	LOG_INF("WebSocket %s disconnected", websocket_kind_name(client->kind));
}

static int websocket_setup(int websocket_socket, struct http_request_ctx *request, void *user_data)
{
	const struct websocket_resource_context *context = user_data;
	int slot = -1;

	ARG_UNUSED(request);

	k_mutex_lock(&websocket_clients_lock, K_FOREVER);
	for (int index = 0; index < WEB_WS_MAX_CLIENTS; index++) {
		if (websocket_clients[index].active &&
		    websocket_clients[index].kind == context->kind) {
			k_mutex_unlock(&websocket_clients_lock);
			LOG_WRN("Only one %s WebSocket is allowed",
				websocket_kind_name(context->kind));
			return -EBUSY;
		}
		if (!websocket_clients[index].active && slot < 0 &&
		    (!websocket_clients[index].thread_started ||
		     k_thread_join(&websocket_threads[index], K_NO_WAIT) == 0)) {
			slot = index;
		}
	}

	if (slot < 0) {
		k_mutex_unlock(&websocket_clients_lock);
		return -ENOMEM;
	}

	websocket_clients[slot].socket = websocket_socket;
	websocket_clients[slot].kind = context->kind;
	websocket_clients[slot].active = true;
	websocket_clients[slot].thread_started = true;

	k_thread_create(&websocket_threads[slot], websocket_stacks[slot],
			K_THREAD_STACK_SIZEOF(websocket_stacks[slot]), websocket_worker,
			&websocket_clients[slot], NULL, NULL, WEB_WS_PRIORITY, 0, K_NO_WAIT);
	k_mutex_unlock(&websocket_clients_lock);

	return 0;
}

/* Zephyr stores user_data as void *, while websocket_setup reads it as
 * const struct websocket_resource_context *. The backing object must satisfy
 * the mutable API boundary without casting away const.
 */
#define DEFINE_WEBSOCKET_RESOURCE(name, websocket_type)                                            \
	static uint8_t name##_receive_buffer[WEB_WS_RX_BUFFER_SIZE];                               \
	static struct websocket_resource_context name##_context = {                                \
		.kind = websocket_type,                                                            \
	};                                                                                         \
	static struct http_resource_detail_websocket name##_resource_detail = {                    \
		.common =                                                                          \
			{                                                                          \
				.type = HTTP_RESOURCE_TYPE_WEBSOCKET,                              \
				.bitmask_of_supported_http_methods = BIT(HTTP_GET),                \
			},                                                                         \
		.cb = websocket_setup,                                                             \
		.data_buffer = name##_receive_buffer,                                              \
		.data_buffer_len = sizeof(name##_receive_buffer),                                  \
		.user_data = &name##_context,                                                      \
	}

DEFINE_WEBSOCKET_RESOURCE(wifi_ws, WEBSOCKET_WIFI);
DEFINE_WEBSOCKET_RESOURCE(temperature_ws, WEBSOCKET_TEMPERATURE);
DEFINE_WEBSOCKET_RESOURCE(humidity_ws, WEBSOCKET_HUMIDITY);
DEFINE_WEBSOCKET_RESOURCE(device_settings_ws, WEBSOCKET_DEVICE_SETTINGS);
DEFINE_WEBSOCKET_RESOURCE(dashboard_ws, WEBSOCKET_DASHBOARD_TOPOLOGY);
DEFINE_WEBSOCKET_RESOURCE(magnetometer_ws, WEBSOCKET_MAGNETOMETER);
DEFINE_WEBSOCKET_RESOURCE(servo_ws, WEBSOCKET_SERVO);

static uint16_t http_service_port = WEB_HTTP_PORT;
HTTP_SERVICE_DEFINE(sht41_http_service, NULL, &http_service_port, WEB_PUBLIC_HTTP_CLIENTS,
		    WEB_SERVER_BACKLOG, NULL, &index_resource_detail.common, NULL);

/* Same server thread, separate listener and reserved global client slot.
 * Public clients cannot consume this slot or connect to the loopback address. */
static const uint8_t health_body[] = "{\"read_only\":true,\"service\":\"dashboard\"}";
static struct http_resource_detail_static health_resource_detail = {
	.common =
		{
			.type = HTTP_RESOURCE_TYPE_STATIC,
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),
			.content_type = "application/json",
		},
	.static_data = health_body,
	.static_data_len = sizeof(health_body) - 1U,
};
static uint16_t health_service_port = CONFIG_OTAFLEET_WEB_DASHBOARD_HEALTH_PORT;
HTTP_SERVICE_DEFINE_EMPTY(otafleet_dashboard_health_service,
			  OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS, &health_service_port, 1, 1,
			  NULL, &health_resource_detail.common, NULL);

HTTP_RESOURCE_DEFINE(index_resource, sht41_http_service, "/", &index_resource_detail);
HTTP_RESOURCE_DEFINE(index_html_resource, sht41_http_service, "/index.html",
		     &index_resource_detail);
HTTP_RESOURCE_DEFINE(app_js_resource, sht41_http_service, "/assets/app.js",
		     &app_js_resource_detail);
HTTP_RESOURCE_DEFINE(app_css_resource, sht41_http_service, "/assets/app.css",
		     &app_css_resource_detail);

HTTP_RESOURCE_DEFINE(device_config_resource, sht41_http_service, "/api/device-config",
		     &device_config_resource_detail);
HTTP_RESOURCE_DEFINE(topology_config_resource, sht41_http_service, "/api/topology-config",
		     &topology_config_resource_detail);
HTTP_RESOURCE_DEFINE(gateway_config_resource, sht41_http_service, "/api/gateway-config",
		     &gateway_config_resource_detail);
HTTP_RESOURCE_DEFINE(wifi_connect_resource, sht41_http_service, "/api/ap-sta",
		     &wifi_connect_resource_detail);
HTTP_RESOURCE_DEFINE(wifi_switch_resource, sht41_http_service, "/api/wifi-switch",
		     &wifi_connect_resource_detail);
HTTP_RESOURCE_DEFINE(toggle_device_resource, sht41_http_service, "/api/toggle-device",
		     &ack_resource_detail);
HTTP_RESOURCE_DEFINE(status_resource, sht41_http_service, "/api/status", &status_resource_detail);

HTTP_RESOURCE_DEFINE(wifi_ws_resource, sht41_http_service, "/ws-api/wifi",
		     &wifi_ws_resource_detail);
HTTP_RESOURCE_DEFINE(temperature_ws_resource, sht41_http_service, "/ws-api/temperature",
		     &temperature_ws_resource_detail);
HTTP_RESOURCE_DEFINE(humidity_ws_resource, sht41_http_service, "/ws-api/humid",
		     &humidity_ws_resource_detail);
HTTP_RESOURCE_DEFINE(device_settings_ws_resource, sht41_http_service, "/ws-api/device-settings",
		     &device_settings_ws_resource_detail);
HTTP_RESOURCE_DEFINE(dashboard_ws_resource, sht41_http_service, "/ws-api/dashboard-topology",
		     &dashboard_ws_resource_detail);
HTTP_RESOURCE_DEFINE(magnetometer_ws_resource, sht41_http_service, "/ws-api/magnetometer",
		     &magnetometer_ws_resource_detail);
HTTP_RESOURCE_DEFINE(servo_ws_resource, sht41_http_service, "/ws-api/servo",
		     &servo_ws_resource_detail);

DNS_SD_REGISTER_TCP_SERVICE(sht41_web, CONFIG_NET_HOSTNAME, "_http", "local", DNS_SD_EMPTY_TXT,
			    WEB_HTTP_PORT);

K_THREAD_STACK_DEFINE(web_startup_stack, WEB_STARTUP_STACK_SIZE);
static struct k_thread web_startup_thread;
static atomic_t web_start_requested;

static void web_startup_worker(void *argument1, void *argument2, void *argument3)
{
	int ret;

	ARG_UNUSED(argument1);
	ARG_UNUSED(argument2);
	ARG_UNUSED(argument3);

	struct mcuboot_img_header header;
	if (boot_read_bank_header(PARTITION_ID(slot0_partition), &header, sizeof(header)) != 0) {
		LOG_ERR("Dashboard cannot read installed firmware version");
		return;
	}
	(void)snprintf(dashboard_version, sizeof(dashboard_version), "%u.%u.%u",
		       header.h.v1.sem_ver.major, header.h.v1.sem_ver.minor,
		       header.h.v1.sem_ver.revision);

	ret = http_server_start();
	if (ret < 0) {
		LOG_ERR("HTTP server startup failed: %d", ret);
		return;
	}
	atomic_set(&web_server_started, 1);

	LOG_INF("Web UI ready at http://%s.local", CONFIG_NET_HOSTNAME);
}

int web_app_start(void)
{
	if (!atomic_cas(&web_start_requested, 0, 1)) {
		return -EALREADY;
	}

	k_thread_create(&web_startup_thread, web_startup_stack,
			K_THREAD_STACK_SIZEOF(web_startup_stack), web_startup_worker, NULL, NULL,
			NULL, WEB_STARTUP_PRIORITY, 0, K_NO_WAIT);
	return 0;
}

bool web_app_server_started(void)
{
	return atomic_get(&web_server_started) != 0;
}
