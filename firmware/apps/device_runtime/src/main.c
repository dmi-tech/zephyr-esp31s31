/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <psa/crypto.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/app_version.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/conn_mgr_monitor.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/dns_resolve.h>
#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
#include <zephyr/net/ethernet.h>
#include <zephyr/net/ethernet_mgmt.h>
#elif defined(CONFIG_OTAFLEET_NETWORK_WIFI)
#include <zephyr/net/wifi_mgmt.h>
#endif
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/phy.h>
#include <zephyr/net/sntp.h>
#include <otafleet_network_time.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include <boot/ota_boot_policy.h>
#include <ota_contract.h>
#include <ota_durable_state.h>
#include <image/ota_image_identity.h>
#include <ota_provisioning.h>
#include <ota_recovery.h>
#include <rollback/ota_rollback_runtime.h>
#include <ota_status_led.h>
#include <boot/ota_test_boot_deadline.h>
#include <ota_transport.h>
#include <ota_watchdog.h>
#include <ota_wire.h>
#include <ota_wifi_config.h>
#include <ota_wifi_remote.h>
#include <network/ota_wifi_setup.h>
#include <profile/profile_runtime.h>

#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
#define OTAFLEET_ETHERNET_NODE DT_ALIAS(otafleet_ethernet)
#endif
#define COMMAND_RESPONSE_SIZE            8192U
#define POLL_INTERVAL                    K_SECONDS(2)
#define ERROR_RETRY_INTERVAL             K_SECONDS(10)
#define NETWORK_WAIT                     K_SECONDS(10)
#define ERROR_RETRY_INTERVAL_MS          INT64_C(10000)
#define NETWORK_WAIT_MS                  INT64_C(10000)
#define TIME_SYNC_TIMEOUT_MS             10000U
#define MINIMUM_TRUSTED_EPOCH            UINT64_C(1704067200)
#define MAXIMUM_TRUSTED_EPOCH            UINT64_C(4102444800)
#define RUNTIME_PROBE_MAGIC              UINT32_C(0x45465052)
/* Retry a lost initial Wi-Fi association within the 120-second test-boot
 * budget. Six network waits with backoff delayed recovery until ~115 s.
 */
#define NETWORK_FAILURES_BEFORE_RECOVERY 2U
#define PROFILE_HEALTH_FAILURE_GRACE_MS  10000U

#if defined(CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFERS_IN_EXTERNAL_RAM)
#define OTAFLEET_RUNTIME_LARGE_BUFFER                                                              \
	__attribute__((section(CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION)))
#else
#define OTAFLEET_RUNTIME_LARGE_BUFFER
#endif

BUILD_ASSERT(CONFIG_OTAFLEET_TEST_BOOT_ABSOLUTE_DEADLINE_SECONDS >=
		     CONFIG_OTAFLEET_TEST_BOOT_SOAK_SECONDS,
	     "test-boot absolute deadline must cover the minimum healthy soak");

LOG_MODULE_REGISTER(device_runtime, LOG_LEVEL_INF);

#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
static const struct device *const ethernet = DEVICE_DT_GET(OTAFLEET_ETHERNET_NODE);
#endif
static struct net_mgmt_event_callback network_callback;
static K_SEM_DEFINE(network_ready, 0, 1);
/* These buffers are used only from the main OTA thread after board RAM init. */
static char command_response[COMMAND_RESPONSE_SIZE] OTAFLEET_RUNTIME_LARGE_BUFFER;
/*
 * These long-lived structures remain in static storage to keep mbedTLS call
 * chains off the main stack. The command page shares the board-selected RAM
 * region with its response buffer when that region is explicitly enabled.
 */
static struct otafleet_ota_provisioning provisioning;
static struct otafleet_ota_durable_state state;
static struct otafleet_ota_command_page page OTAFLEET_RUNTIME_LARGE_BUFFER;
static int64_t profile_health_failure_started_ms = -1;
static struct otafleet_ota_test_boot_deadline test_boot_absolute_deadline;

struct otafleet_runtime_probe {
	uint32_t magic;
	uint32_t boot_count;
	uint32_t reset_cause;
	uint32_t stage;
	int32_t result;
	int32_t last_poll_result;
	uint32_t poll_count;
	uint32_t network_timeouts;
	uint32_t consecutive_network_failures;
	uint32_t network_recoveries;
	int32_t device_ready;
	int32_t link_up;
	int32_t interface_up;
	int32_t carrier_up;
	int32_t dhcp_state;
	uint32_t dhcp_attempts;
	int32_t clock_sync_result;
	int32_t last_parse_result;
	int32_t last_validation_result;
	int32_t last_phase_result;
};

__noinit volatile struct otafleet_runtime_probe otafleet_runtime_probe;

/* Bounded non-secret breadcrumbs survive a warm watchdog reset. They make
 * physical recovery distinguish a blocked operation from a rejected boot,
 * without changing watchdog timing or storing requests/credentials in logs.
 */
struct otafleet_boot_trace_entry {
	uint32_t boot_count;
	uint32_t stage;
	uint32_t phase;
	int32_t result;
};
#define BOOT_TRACE_MAGIC UINT32_C(0x45464254)
__noinit volatile struct {
	uint32_t magic;
	uint32_t next;
	struct otafleet_boot_trace_entry entries[32];
} otafleet_boot_trace;

static void boot_trace(uint32_t stage, int result)
{
	uint32_t index;

	if (otafleet_boot_trace.magic != BOOT_TRACE_MAGIC) {
		otafleet_boot_trace.magic = 0U;
		otafleet_boot_trace.next = 0U;
		for (size_t clear_index = 0U; clear_index < ARRAY_SIZE(otafleet_boot_trace.entries);
		     ++clear_index) {
			otafleet_boot_trace.entries[clear_index].boot_count = 0U;
			otafleet_boot_trace.entries[clear_index].stage = 0U;
			otafleet_boot_trace.entries[clear_index].phase = 0U;
			otafleet_boot_trace.entries[clear_index].result = 0;
		}
		otafleet_boot_trace.magic = BOOT_TRACE_MAGIC;
	}
	index = otafleet_boot_trace.next % ARRAY_SIZE(otafleet_boot_trace.entries);
	otafleet_boot_trace.entries[index].boot_count = otafleet_runtime_probe.boot_count;
	otafleet_boot_trace.entries[index].stage = stage;
	otafleet_boot_trace.entries[index].phase = state.phase;
	otafleet_boot_trace.entries[index].result = result;
	++otafleet_boot_trace.next;
}

static void runtime_probe(uint32_t stage, int result)
{
	otafleet_runtime_probe.stage = stage;
	otafleet_runtime_probe.result = result;
}

static struct net_if *network_interface(void)
{
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	return net_if_get_wifi_sta();
#else
	return net_if_lookup_by_dev(ethernet);
#endif
}

static void runtime_probe_link(void)
{
	struct net_if *iface = network_interface();
#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
	struct phy_link_state link = {0};
	const struct device *phy = iface != NULL ? net_eth_get_phy(iface) : NULL;
#elif defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	struct wifi_iface_status status = {0};
	int result;
#endif

	otafleet_runtime_probe.device_ready =
		iface != NULL && device_is_ready(net_if_get_device(iface)) ? 1 : 0;
	otafleet_runtime_probe.interface_up = iface != NULL && net_if_is_up(iface) ? 1 : 0;
	otafleet_runtime_probe.carrier_up = iface != NULL && net_if_is_carrier_ok(iface) ? 1 : 0;
	if (iface != NULL) {
		otafleet_runtime_probe.dhcp_state = iface->config.dhcpv4.state;
		otafleet_runtime_probe.dhcp_attempts = iface->config.dhcpv4.attempts;
	}
#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
	if (phy == NULL || !device_is_ready(phy) || phy_get_link_state(phy, &link) != 0) {
		otafleet_runtime_probe.link_up = -1;
	} else {
		otafleet_runtime_probe.link_up = link.is_up ? 1 : 0;
	}
#elif defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	result = iface == NULL
			 ? -ENODEV
			 : net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, iface, &status, sizeof(status));
	otafleet_runtime_probe.link_up =
		result == 0 ? (status.state == WIFI_STATE_COMPLETED ? 1 : 0) : -1;
#endif
}

#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
static int configure_stable_mac(struct net_if *iface)
{
#if DT_NODE_HAS_COMPAT(DT_ALIAS(otafleet_ethernet), wiznet_w5500)
	static const struct spi_dt_spec w5500_spi =
		SPI_DT_SPEC_GET(OTAFLEET_ETHERNET_NODE, SPI_WORD_SET(8));
	uint8_t read_command[] = {0x00U, 0x09U, 0x00U};
	uint8_t readback[sizeof(struct net_eth_addr)];
	uint8_t mode_write_command[] = {0x00U, 0x00U, 0x0cU};
	uint8_t mode_read_command[] = {0x00U, 0x00U, 0x08U};
	uint8_t mode = 0x04U;
	uint8_t mode_readback = 0U;
	const struct spi_buf read_tx_buffer = {
		.buf = read_command,
		.len = sizeof(read_command),
	};
	const struct spi_buf_set read_tx = {
		.buffers = &read_tx_buffer,
		.count = 1U,
	};
	const struct spi_buf read_rx_buffers[] = {
		{.buf = NULL, .len = sizeof(read_command)},
		{.buf = readback, .len = sizeof(readback)},
	};
	const struct spi_buf_set read_rx = {
		.buffers = read_rx_buffers,
		.count = ARRAY_SIZE(read_rx_buffers),
	};
	const struct spi_buf mode_write_buffers[] = {
		{.buf = mode_write_command, .len = sizeof(mode_write_command)},
		{.buf = &mode, .len = sizeof(mode)},
	};
	const struct spi_buf_set mode_write = {
		.buffers = mode_write_buffers,
		.count = ARRAY_SIZE(mode_write_buffers),
	};
	const struct spi_buf mode_read_tx_buffer = {
		.buf = mode_read_command,
		.len = sizeof(mode_read_command),
	};
	const struct spi_buf_set mode_read_tx = {
		.buffers = &mode_read_tx_buffer,
		.count = 1U,
	};
	const struct spi_buf mode_read_rx_buffers[] = {
		{.buf = NULL, .len = sizeof(mode_read_command)},
		{.buf = &mode_readback, .len = sizeof(mode_readback)},
	};
	const struct spi_buf_set mode_read_rx = {
		.buffers = mode_read_rx_buffers,
		.count = ARRAY_SIZE(mode_read_rx_buffers),
	};
#endif
	struct ethernet_req_params params = {0};
	uint8_t device_id[8];
	ssize_t length;
	int result;

	length = hwinfo_get_device_eui64(device_id);
	if (length != 0) {
		length = hwinfo_get_device_id(device_id, sizeof(device_id));
		if (length < 6) {
			return -ENODATA;
		}
	}
	memcpy(params.mac_address.addr, device_id, sizeof(params.mac_address.addr));
	params.mac_address.addr[0] &= (uint8_t)~0x01U;
	params.mac_address.addr[0] |= 0x02U;
#if DT_NODE_HAS_COMPAT(DT_ALIAS(otafleet_ethernet), wiznet_w5500)
	/*
	 * The W5500 filters unicast traffic against SHAR.  Its upstream
	 * set_config callback currently discards the SPI write status, so a
	 * transient write failure can leave SHAR at the boot-time random MAC.
	 * Moreover, its MACRAW hardware filter is initialized before the runtime
	 * MAC is applied and can continue rejecting unicast frames for the new
	 * address.  DHCP broadcasts then work, but ARP, DNS and HTTPS replies
	 * disappear.  Read SHAR back, disable only the W5500 hardware MAC filter,
	 * and retain Zephyr's Ethernet L2 filtering in software.
	 */
	if (!spi_is_ready_dt(&w5500_spi)) {
		return -ENODEV;
	}
	for (uint32_t attempt = 0U; attempt < 3U; ++attempt) {
		result = net_mgmt(NET_REQUEST_ETHERNET_SET_MAC_ADDRESS, iface, &params,
				  sizeof(params));
		if (result != 0) {
			return result;
		}
		result = spi_transceive_dt(&w5500_spi, &read_tx, &read_rx);
		if (result == 0 &&
		    memcmp(readback, params.mac_address.addr, sizeof(readback)) == 0) {
			result = spi_write_dt(&w5500_spi, &mode_write);
			if (result == 0) {
				result =
					spi_transceive_dt(&w5500_spi, &mode_read_tx, &mode_read_rx);
			}
			if (result == 0 && mode_readback == mode) {
				return 0;
			}
		}
		k_msleep(1);
	}
	return result != 0 ? result : -EIO;
#else
	return net_mgmt(NET_REQUEST_ETHERNET_SET_MAC_ADDRESS, iface, &params, sizeof(params));
#endif
}
#endif

#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
static int connect_wifi(struct net_if *iface, const struct otafleet_ota_provisioning *provisioning)
{
	struct wifi_connect_req_params parameters = {
		.ssid = (const uint8_t *)provisioning->wifi_ssid,
		.ssid_length = (uint8_t)strlen(provisioning->wifi_ssid),
		.psk = provisioning->wifi_psk,
		.psk_length = provisioning->wifi_psk_length,
		.band = WIFI_FREQ_BAND_UNKNOWN,
		.channel = WIFI_CHANNEL_ANY,
		.security = WIFI_SECURITY_TYPE_PSK,
		.mfp = WIFI_MFP_OPTIONAL,
		.timeout = 10,
	};

	return net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &parameters, sizeof(parameters));
}

static int reconnect_wifi(struct net_if *iface,
			  const struct otafleet_ota_provisioning *provisioning)
{
	struct wifi_iface_status status = {0};
	int result = net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, iface, &status, sizeof(status));

	if (result != 0) {
		return result;
	}
	if (status.state == WIFI_STATE_COMPLETED) {
		return 0;
	}
	if (status.state != WIFI_STATE_DISCONNECTED && status.state != WIFI_STATE_INACTIVE) {
		/* Disconnect is asynchronous in the ESP32 driver. Connecting again
		 * immediately races its state transition and returns EALREADY without
		 * starting a new association. Wait for the driver to become idle before
		 * retrying; the bounded wait also keeps recovery watchdog-safe.
		 */
		result = net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0U);
		if (result != 0 && result != -ENOTCONN) {
			return result;
		}
		for (uint32_t elapsed = 0U; elapsed < 2000U; elapsed += 50U) {
			(void)otafleet_ota_watchdog_feed();
			k_msleep(50);
			result = net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, iface, &status,
					  sizeof(status));
			if (result != 0) {
				return result;
			}
			if (status.state == WIFI_STATE_DISCONNECTED ||
			    status.state == WIFI_STATE_INACTIVE) {
				break;
			}
		}
		if (status.state != WIFI_STATE_DISCONNECTED &&
		    status.state != WIFI_STATE_INACTIVE) {
			return -ETIMEDOUT;
		}
	}

	result = connect_wifi(iface, provisioning);
	/* EALREADY here means the driver did not accept this recovery attempt;
	 * report it so the bounded outer retry can inspect and recover again.
	 */
	return result == -EALREADY ? -EINPROGRESS : result;
}
#endif

static int configure_network(const struct otafleet_ota_provisioning *provisioning)
{
	struct net_if *iface = network_interface();
	int result;

	runtime_probe(70U, 0);
	if (iface == NULL || !device_is_ready(net_if_get_device(iface))) {
		return -ENODEV;
	}
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	if (strcmp(provisioning->network_link, "wifi") != 0 ||
	    strcmp(provisioning->network_mode, "dhcp") != 0) {
		return -EPROTOTYPE;
	}
	result = net_if_up(iface);
	runtime_probe(72U, result);
	if (result != 0 && result != -EALREADY) {
		return result;
	}
	result = connect_wifi(iface, provisioning);
	runtime_probe(71U, result);
	if (result != 0 && result != -EALREADY) {
		return result;
	}
	net_dhcpv4_start(iface);
	runtime_probe(73U, 0);
	return 0;
#else
	struct net_in_addr address;
	struct net_in_addr netmask;
	struct net_in_addr gateway;
	const char *dns_servers[] = {provisioning->static_dns, NULL};

	if (strcmp(provisioning->network_link, "ethernet") != 0) {
		return -EPROTOTYPE;
	}
	result = configure_stable_mac(iface);
	if (result != 0) {
		return result;
	}
	runtime_probe(71U, 0);
	if (strcmp(provisioning->network_mode, "dhcp") == 0) {
		result = net_if_up(iface);
		runtime_probe(72U, result);
		if (result != 0 && result != -EALREADY) {
			return result;
		}
		net_dhcpv4_start(iface);
		runtime_probe(73U, 0);
		return 0;
	}
	if (net_addr_pton(AF_INET, provisioning->static_ipv4, &address) != 0 ||
	    net_addr_pton(AF_INET, provisioning->static_netmask, &netmask) != 0 ||
	    net_addr_pton(AF_INET, provisioning->static_gateway, &gateway) != 0) {
		return -EINVAL;
	}
	runtime_probe(76U, 0);
	if (net_if_ipv4_addr_add(iface, &address, NET_ADDR_MANUAL, 0U) == NULL) {
		return -EADDRNOTAVAIL;
	}
	runtime_probe(77U, 0);
	if (!net_if_ipv4_set_netmask_by_addr(iface, &address, &netmask)) {
		return -EADDRNOTAVAIL;
	}
	runtime_probe(74U, 0);
	net_if_ipv4_set_gw(iface, &gateway);
	result = dns_resolve_reconfigure(dns_resolve_get_default(), dns_servers, NULL,
					 DNS_SOURCE_MANUAL);
	runtime_probe(75U, result);
	if (result != 0) {
		return result;
	}
	result = net_if_up(iface);
	runtime_probe(72U, result);
	return result == -EALREADY ? 0 : result;
#endif
}

static int apply_dns_policy(const struct otafleet_ota_provisioning *provisioning)
{
	struct net_if *iface = network_interface();
	struct dns_resolve_context *resolver = dns_resolve_get_default();
	const char *dns_servers[] = {
		provisioning->dns_override,
		provisioning->dns_fallback[0] != '\0' ? provisioning->dns_fallback : NULL,
		NULL,
	};

	if (strcmp(provisioning->network_mode, "dhcp") != 0 ||
	    provisioning->dns_override[0] == '\0') {
		return 0;
	}
	if (iface == NULL || resolver == NULL) {
		return -ENODEV;
	}
	if (net_if_get_by_iface(iface) <= 0) {
		return -ENODEV;
	}

	/*
	 * DHCP owns the address, gateway and lease lifecycle, but its DNS server is
	 * not necessarily authoritative for private OTA hostnames. Once a primary
	 * override is provisioned, use the ordered provisioned pair exclusively.
	 * This prevents a router returning NXDOMAIN from starving the authoritative
	 * site DNS while retaining failover without embedding customer addresses in
	 * firmware.
	 */
	/* CONFIG_DNS_RECONFIGURE_CLEANUP makes this an atomic replacement.
	 * The source-removal API rejects interface index zero; the old path therefore
	 * stopped at -EINVAL before reaching SNTP/TLS.
	 */
	return dns_resolve_reconfigure(resolver, dns_servers, NULL, DNS_SOURCE_MANUAL);
}

static int64_t current_time_ms(void)
{
	struct timespec now;

	if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
		return 0;
	}
	return (int64_t)now.tv_sec * INT64_C(1000) + now.tv_nsec / 1000000;
}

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

static int synchronize_clock(const struct otafleet_ota_provisioning *provisioning,
			     uint32_t timeout_ms)
{
	struct sntp_time network_time = {0};
	struct timespec realtime;
	int result;

	if (timeout_ms == 0U) {
		return -ETIMEDOUT;
	}
	runtime_probe(13U, 0);
	result =
		otafleet_network_time_sync_ipv4(provisioning->time_host, timeout_ms, &network_time);
	if (result == 0 && (network_time.seconds < MINIMUM_TRUSTED_EPOCH ||
			    network_time.seconds > MAXIMUM_TRUSTED_EPOCH)) {
		result = -ERANGE;
	}
	if (result == 0) {
		realtime.tv_sec = (time_t)network_time.seconds;
		realtime.tv_nsec =
			(long)(((uint64_t)network_time.fraction * UINT64_C(1000000000)) >> 32);
		result = clock_settime(CLOCK_REALTIME, &realtime) == 0 ? 0 : -errno;
	}
	otafleet_runtime_probe.clock_sync_result = result;
	runtime_probe(14U, result);
	return result;
}

static void network_event(struct net_mgmt_event_callback *callback, uint64_t event,
			  struct net_if *iface)
{
	/* AP association is not an OTA station association. L4 aggregation excludes
	 * the setup interface separately in otafleet_wifi_setup_init(). */
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	if ((event == NET_EVENT_WIFI_CONNECT_RESULT || event == NET_EVENT_WIFI_DISCONNECT_RESULT) &&
	    iface != network_interface()) {
		return;
	}
#else
	ARG_UNUSED(iface);
#endif

	if (event == NET_EVENT_L4_CONNECTED) {
		k_sem_give(&network_ready);
	} else if (event == NET_EVENT_L4_DISCONNECTED) {
		k_sem_reset(&network_ready);
	}
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
	else if (event == NET_EVENT_WIFI_CONNECT_RESULT) {
		const struct wifi_status *status = callback->info;

		if (status == NULL || status->status != 0) {
			LOG_ERR("Wi-Fi association failed: %d",
				status != NULL ? status->status : -ENODATA);
		} else {
			LOG_INF("Wi-Fi association completed");
		}
	} else if (event == NET_EVENT_WIFI_DISCONNECT_RESULT) {
		const struct wifi_status *status = callback->info;

		k_sem_reset(&network_ready);
		LOG_WRN("Wi-Fi disconnected: %d", status != NULL ? status->status : -ENODATA);
	}
#else
	ARG_UNUSED(callback);
#endif
}

#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
static void reconcile_ethernet_carrier_from_phy(struct net_if *iface)
{
	struct phy_link_state link = {0};
	const struct device *phy;

	if (iface == NULL || net_if_is_carrier_ok(iface)) {
		return;
	}
	phy = net_eth_get_phy(iface);
	if (phy == NULL || !device_is_ready(phy) || phy_get_link_state(phy, &link) != 0 ||
	    !link.is_up) {
		return;
	}
	/* Some SPI Ethernet drivers cache PHY-up separately from the Zephyr
	 * interface carrier flag. An interface restart can clear the latter while
	 * the cached physical state remains up, preventing the driver from emitting
	 * another transition. Restore only a PHY-proven carrier; never infer link
	 * from a board name, address or elapsed time.
	 */
	net_eth_carrier_on(iface);
	conn_mgr_mon_resend_status();
}
#endif

static void reconcile_network_ready_from_interface(void)
{
	struct net_if *iface = network_interface();

#if defined(CONFIG_OTAFLEET_NETWORK_ETHERNET)
	reconcile_ethernet_carrier_from_phy(iface);
#endif
	bool ready = iface != NULL && net_if_is_up(iface) && net_if_is_carrier_ok(iface) &&
		     net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED) != NULL;

	/* L4 events are advisory and may be dropped while a constrained MCU event
	 * queue is processing Wi-Fi scan/association traffic. The authoritative
	 * fallback is the live interface state plus a preferred IPv4 address. DNS,
	 * clock and mutually-authenticated HTTPS are still proven separately before
	 * the device is considered healthy or an image can be confirmed.
	 */
	if (ready) {
		k_sem_give(&network_ready);
	} else {
		k_sem_reset(&network_ready);
	}
}

static void network_recovery_succeeded(void)
{
	otafleet_runtime_probe.consecutive_network_failures = 0U;
	otafleet_runtime_probe.network_recoveries = 0U;
}

static void watchdog_sleep(k_timeout_t delay)
{
	/* Intentional backoff is healthy progress, not a watchdog fault. */
	(void)otafleet_ota_watchdog_feed();
	k_sleep(delay);
	(void)otafleet_ota_watchdog_feed();
}

static int watchdog_startup_checkpoint(const char *operation)
{
	int result = otafleet_ota_watchdog_feed();

	if (result != 0) {
		LOG_ERR("Hardware watchdog checkpoint failed after %s: %d", operation, result);
	}
	return result;
}

static int64_t test_boot_clamped_wait_ms(int64_t requested_wait_ms)
{
	if (boot_is_img_confirmed()) {
		return requested_wait_ms;
	}
	return otafleet_ota_test_boot_deadline_clamp_wait_ms(&test_boot_absolute_deadline,
							     k_uptime_get(), requested_wait_ms);
}

static void watchdog_test_boot_sleep(int64_t requested_wait_ms)
{
	int64_t wait_ms = test_boot_clamped_wait_ms(requested_wait_ms);

	if (wait_ms <= 0) {
		return;
	}
	(void)otafleet_ota_watchdog_feed();
	k_sleep(K_MSEC(wait_ms));
	(void)otafleet_ota_watchdog_feed();
}

static void recover_network(const struct otafleet_ota_provisioning *provisioning)
{
	struct net_if *iface;
	int result;

	/* Zephyr's interface/DHCP recovery calls do not accept a caller deadline.
	 * They are finite driver operations, so the caller checks the absolute
	 * test-boot deadline immediately after this function returns. This may add
	 * one bounded driver-operation overrun; it can never restart the deadline.
	 */
	++otafleet_runtime_probe.consecutive_network_failures;
	if (otafleet_runtime_probe.consecutive_network_failures <
	    NETWORK_FAILURES_BEFORE_RECOVERY) {
		return;
	}
	otafleet_runtime_probe.consecutive_network_failures = 0U;
	if (otafleet_runtime_probe.network_recoveries < UINT32_MAX) {
		++otafleet_runtime_probe.network_recoveries;
	}
	k_sem_reset(&network_ready);
	iface = network_interface();
	if (iface != NULL) {
		if (strcmp(provisioning->network_mode, "dhcp") == 0) {
			/* A transient DNS/TLS failure does not invalidate a healthy
			 * DHCP lease. Restarting a still-bound lease removes the manual
			 * production DNS override and leaves the board pingable but unable
			 * to resolve its HTTPS control-plane hostname. Restore DNS in place
			 * while carrier, interface and lease are all healthy; restart DHCP
			 * only when the lease or link is actually gone.
			 */
			if (net_if_is_up(iface) && net_if_is_carrier_ok(iface) &&
			    iface->config.dhcpv4.state == NET_DHCPV4_BOUND) {
				result = apply_dns_policy(provisioning);
				if (result == 0) {
					LOG_WRN("Restored OTA DNS policy on the active DHCP lease");
					conn_mgr_mon_resend_status();
					runtime_probe_link();
					return;
				}
				LOG_WRN("Cannot restore OTA DNS policy in place: %d", result);
			}
			/* Connection Manager may have lowered the interface after the
			 * carrier disappeared. Restarting DHCP on that interface leaves
			 * the board permanently offline even after the cable returns.
			 */
			result = net_if_up(iface);
			if (result == 0 || result == -EALREADY) {
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
				result = reconnect_wifi(iface, provisioning);
				if (result != 0) {
					LOG_ERR("Cannot reconnect Wi-Fi after OTA network failure: "
						"%d",
						result);
					conn_mgr_mon_resend_status();
					runtime_probe_link();
					return;
				}
#endif
				LOG_WRN("Restarting DHCP after repeated OTA network failures");
				net_dhcpv4_restart(iface);
			} else {
				LOG_ERR("Cannot restore network interface before DHCP: %d", result);
			}
		} else {
			LOG_WRN("Cycling static interface after repeated OTA network failures");
			(void)net_if_down(iface);
			(void)net_if_up(iface);
		}
	}
	conn_mgr_mon_resend_status();
	runtime_probe_link();
	/*
	 * An Internet outage is not a software hang. Keep retrying in a bounded
	 * offline state and continue servicing the hardware watchdog. The IWDG
	 * remains responsible for genuinely stalled execution.
	 */
}

static int report_and_advance(const struct otafleet_ota_provisioning *provisioning,
			      struct otafleet_ota_durable_state *state, const char *code)
{
	char previous_event_head_sha256[sizeof(state->event_head_sha256)];
	char pending_event_occurred_at[sizeof(state->pending_event_occurred_at)];
	uint32_t pending_event_sequence;
	uint32_t previous_sequence = state->next_event_sequence;

	(void)snprintf(previous_event_head_sha256, sizeof(previous_event_head_sha256), "%s",
		       state->event_head_sha256);
	int result = otafleet_ota_report_event(provisioning, state, code);

	/* Recover only an exact server-acknowledged event after power loss between
	 * remote acknowledgement and the local durable checkpoint. The transport
	 * verifies all command and event bindings before it returns success.
	 */
	if (result == -ESTALE) {
		result = otafleet_ota_reconcile_event(provisioning, state, code);
	}

	if (result == 0) {
		(void)snprintf(pending_event_occurred_at, sizeof(pending_event_occurred_at), "%s",
			       state->pending_event_occurred_at);
		pending_event_sequence = state->pending_event_sequence;
		++state->next_event_sequence;
		state->pending_event_sequence = 0U;
		state->pending_event_occurred_at[0] = '\0';
		result = otafleet_ota_durable_save(state);
		if (result != 0) {
			/* The server may already hold the event. Restore the exact
			 * persisted pre-ack record in memory so the next retry sends the
			 * same event ID, timestamp, hash chain and canonical body.
			 */
			state->next_event_sequence = previous_sequence;
			(void)snprintf(state->event_head_sha256, sizeof(state->event_head_sha256),
				       "%s", previous_event_head_sha256);
			state->pending_event_sequence = pending_event_sequence;
			(void)snprintf(state->pending_event_occurred_at,
				       sizeof(state->pending_event_occurred_at), "%s",
				       pending_event_occurred_at);
			otafleet_ota_state_seal(state);
		}
	}
	return result;
}

static int report_phase_event_once(const struct otafleet_ota_provisioning *provisioning,
				   struct otafleet_ota_durable_state *state, const char *code,
				   uint32_t expected_sequence)
{
	if (state->next_event_sequence < expected_sequence) {
		return -EBADMSG;
	}
	if (state->next_event_sequence == expected_sequence) {
		return report_and_advance(provisioning, state, code);
	}
	/* report_and_advance durably increments next_event_sequence before it
	 * returns success.  A later retry in the same phase therefore means the
	 * evidence was already acknowledged.  Older runtimes could prepare an
	 * additional duplicate before learning this rule; discard only that
	 * phase-local pending duplicate while preserving the event hash head and
	 * monotonically increasing sequence for the terminal event.
	 */
	if (state->pending_event_sequence != 0U) {
		state->pending_event_sequence = 0U;
		state->pending_event_occurred_at[0] = '\0';
		return otafleet_ota_durable_save(state);
	}
	return 0;
}

static void finish_transaction(struct otafleet_ota_durable_state *state)
{
	(void)snprintf(state->cursor, sizeof(state->cursor), "%s", state->active_request.cursor);
	memset(&state->active_request, 0, sizeof(state->active_request));
	memset(state->active_signature, 0, sizeof(state->active_signature));
	state->active_signature_len = 0U;
	state->candidate_armed_at_ms = 0;
	state->candidate_failed_at_ms = 0;
	state->downloaded_size = 0U;
	state->transaction_started_at[0] = '\0';
	state->event_head_sha256[0] = '\0';
	state->pending_event_occurred_at[0] = '\0';
	state->pending_event_sequence = 0U;
	state->phase = OTAFLEET_OTA_PHASE_IDLE;
}

static void confirm_transaction_inventory(struct otafleet_ota_durable_state *state)
{
	(void)snprintf(state->installed_version, sizeof(state->installed_version), "%s",
		       state->active_request.target_version);
	state->confirmed_route = state->active_request.route;
	(void)snprintf(state->confirmed_route_sha256, sizeof(state->confirmed_route_sha256), "%s",
		       state->active_request.route_sha256);
	state->confirmed_route_valid = true;
}

static bool active_transaction_expired(const struct otafleet_ota_durable_state *state)
{
	if (state->phase != OTAFLEET_OTA_PHASE_ACCEPTED &&
	    state->phase != OTAFLEET_OTA_PHASE_DOWNLOADING &&
	    state->phase != OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED) {
		return false;
	}
	return state->active_request.expires_at_ms > 0 &&
	       state->active_request.expires_at_ms <= current_time_ms();
}

static int expire_active_transaction(const struct otafleet_ota_provisioning *provisioning,
				     struct otafleet_ota_durable_state *state)
{
	int result = report_and_advance(provisioning, state, "expired");

	/* A legacy record can still point at sequence 1 while its accepted event is
	 * immutable on the server. Rebuild that exact checkpoint first, then append
	 * the normal terminal expiry. Any other conflicting event remains blocked.
	 */
	if (result == -ESTALE && state->phase == OTAFLEET_OTA_PHASE_ACCEPTED &&
	    state->next_event_sequence == 1U) {
		result = report_and_advance(provisioning, state, "accepted");
		if (result == 0) {
			result = report_and_advance(provisioning, state, "expired");
		}
	}

	if (result == 0 || result == -EALREADY) {
		finish_transaction(state);
		result = otafleet_ota_durable_save(state);
	}
	return result;
}

static int accept_command(const struct otafleet_ota_provisioning *provisioning,
			  struct otafleet_ota_durable_state *state,
			  const struct otafleet_ota_command_page *page)
{
	const struct otafleet_ota_request *request = &page->request;
	struct otafleet_ota_replay_state replay = {0};
	enum otafleet_ota_validation validation;

	(void)snprintf(replay.last_transaction_id, sizeof(replay.last_transaction_id), "%s",
		       state->last_transaction_id);
	(void)snprintf(replay.last_idempotency_key, sizeof(replay.last_idempotency_key), "%s",
		       state->last_idempotency_key);
	validation = otafleet_ota_validate_request(
		request, provisioning->executor_id, &replay, current_time_ms(),
		PARTITION_SIZE(slot1_partition), page->route_digest_valid, page->signed_manifest,
		page->signed_manifest_length, page->signature, page->signature_length,
		otafleet_ota_verify_ed25519_signature,
		(void *)(uintptr_t)provisioning->command_key_psa_id);
	if (!otafleet_ota_artifact_url_allowed(request->artifact.url,
					       provisioning->artifact_host)) {
		validation = OTAFLEET_OTA_INSECURE_ARTIFACT;
	}
	if (validation == OTAFLEET_OTA_VALID) {
		validation = otafleet_ota_validate_durable_version_transition(
			request, state->installed_version);
	}
	otafleet_runtime_probe.last_validation_result = validation;
	if (validation != OTAFLEET_OTA_VALID) {
		LOG_ERR("Command rejected by fail-closed policy: %d", validation);
		return validation == OTAFLEET_OTA_REPLAY ? -EALREADY : -EACCES;
	}

	state->active_request = *request;
	memcpy(state->active_signature, page->signature, page->signature_length);
	state->active_signature_len = page->signature_length;
	state->candidate_armed_at_ms = 0;
	state->candidate_failed_at_ms = 0;
	(void)snprintf(state->last_transaction_id, sizeof(state->last_transaction_id), "%s",
		       request->transaction_id);
	(void)snprintf(state->last_idempotency_key, sizeof(state->last_idempotency_key), "%s",
		       request->idempotency_key);
	state->next_event_sequence = 1U;
	state->event_head_sha256[0] = '\0';
	/* Keep transaction evidence deterministic across an explicit factory
	 * reprovision. Command validity still uses the synchronized current clock.
	 */
	if (time_ms_rfc3339(request->created_at_ms, state->transaction_started_at) != 0) {
		return -ENODATA;
	}
	state->phase = OTAFLEET_OTA_PHASE_ACCEPTED;
	return otafleet_ota_durable_save(state);
}

static void
rollback_fingerprint_to_hex(const uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE],
			    char output[OTAFLEET_OTA_SHA256_HEX_LEN + 1U])
{
	static const char hex[] = "0123456789abcdef";

	for (size_t index = 0U; index < OTAFLEET_ROLLBACK_FINGERPRINT_SIZE; ++index) {
		output[index * 2U] = hex[fingerprint[index] >> 4U];
		output[index * 2U + 1U] = hex[fingerprint[index] & 0x0fU];
	}
	output[OTAFLEET_OTA_SHA256_HEX_LEN] = '\0';
}

static int authorize_reverted_candidate_rollback(struct otafleet_ota_durable_state *state)
{
	uint8_t recovery_fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	char recovery_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_local_rollback_proof proof;
	int64_t failed_at_ms;
	int result;

	if (state == NULL || state->phase != OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT) {
		return -EPERM;
	}
	result = otafleet_rollback_runtime_reverted_candidate_recovery_fingerprint(
		recovery_fingerprint);
	if (result != 0) {
		return result;
	}
	failed_at_ms = current_time_ms();
	if (failed_at_ms <= 0 || state->candidate_armed_at_ms == 0 ||
	    failed_at_ms < state->candidate_armed_at_ms) {
		return -EKEYREJECTED;
	}
	if (state->candidate_failed_at_ms == 0) {
		state->candidate_failed_at_ms = failed_at_ms;
		result = otafleet_ota_durable_save(state);
		if (result != 0) {
			return result;
		}
	}
	rollback_fingerprint_to_hex(recovery_fingerprint, recovery_sha256);
	proof = (struct otafleet_ota_local_rollback_proof){
		.candidate = &state->active_request,
		.candidate_signature = state->active_signature,
		.candidate_signature_len = state->active_signature_len,
		.prior_version = state->installed_version,
		.prior_artifact_sha256 = recovery_sha256,
		.candidate_armed_at_ms = state->candidate_armed_at_ms,
		.candidate_failed_at_ms = state->candidate_failed_at_ms,
		.candidate_failed = true,
	};
	return otafleet_ota_authorize_local_rollback(&proof) == OTAFLEET_OTA_VALID ? 0
										   : -EKEYREJECTED;
}

static int cleanup_reverted_candidate_journal(struct otafleet_ota_durable_state *state)
{
	bool journal_is_disarmed = false;
	bool journal_layout_is_reverted = false;
	int result;

	result = otafleet_rollback_runtime_is_disarmed(&journal_is_disarmed);
	if (result != 0 || journal_is_disarmed) {
		return result;
	}
	result = otafleet_rollback_runtime_reverted_candidate_matches(&journal_layout_is_reverted);
	if (result != 0 || !journal_layout_is_reverted) {
		return result;
	}
	result = authorize_reverted_candidate_rollback(state);
	if (result != 0) {
		return result;
	}
	return otafleet_rollback_runtime_disarm_reverted_candidate();
}

static int resume_transaction(const struct otafleet_ota_provisioning *provisioning,
			      struct otafleet_ota_durable_state *state)
{
	bool secondary_image_matches_target = false;
	int64_t candidate_armed_at_ms;
	int result;

	/* A power cycle must not resurrect an accepted/downloaded command after its
	 * signed validity window.  Emit one terminal event with the existing
	 * durable hash chain, then advance the cursor and clear only transaction
	 * state.  OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING is deliberately excluded:
	 * once MCUboot is armed, boot health rather than wall-clock expiry owns the
	 * outcome.
	 */
	if (active_transaction_expired(state)) {
		LOG_WRN("Expiring stale durable OTA transaction");
		return expire_active_transaction(provisioning, state);
	}

	switch (state->phase) {
	case OTAFLEET_OTA_PHASE_ACCEPTED:
		otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_DOWNLOADING);
		result = report_phase_event_once(provisioning, state, "accepted", 1U);
		if (result == 0) {
			state->phase = OTAFLEET_OTA_PHASE_DOWNLOADING;
			result = otafleet_ota_durable_save(state);
		}
		return result;

	case OTAFLEET_OTA_PHASE_DOWNLOADING:
		otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_DOWNLOADING);
		result = otafleet_ota_download_artifact(provisioning,
							&state->active_request.artifact);
		if (result == 0) {
			otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_VERIFYING);
			state->downloaded_size = state->active_request.artifact.size;
			state->phase = OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED;
			result = otafleet_ota_durable_save(state);
		}
		return result;

	case OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED:
		boot_trace(80U, 0);
		otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_VERIFYING);
		result = otafleet_ota_downloaded_image_matches(state,
							       &secondary_image_matches_target);
		if (result != 0) {
			return result;
		}
		if (otafleet_ota_verified_image_action(secondary_image_matches_target) ==
		    OTAFLEET_OTA_VERIFIED_IMAGE_RECORD_FAILED) {
			/* A physical factory flash clears slot1 but deliberately keeps
			 * identity/settings. It can therefore encounter a durable phase
			 * from an interrupted earlier OTA. Never arm an erased or corrupted
			 * secondary slot; record a fail-closed terminal outcome instead.
			 */
			LOG_ERR("Verified OTA state has no matching secondary image");
			state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
			return otafleet_ota_durable_save(state);
		}
		result = report_phase_event_once(provisioning, state, "artifact_verified", 2U);
		boot_trace(81U, result);
		if (result != 0) {
			return result;
		}
		/* Verification and its evidence upload can straddle the signed command
		 * deadline.  Recheck immediately before changing either rollback state or
		 * the MCUboot trailer so an already-expired command can never boot merely
		 * because it was valid when the download began.
		 */
		if (active_transaction_expired(state)) {
			LOG_WRN("Verified OTA transaction expired before MCUboot arm");
			return expire_active_transaction(provisioning, state);
		}
		/* Capture both identities before the swap: slot1 is the candidate and
		 * slot0 is the last known-good recovery. This journal is consumed by
		 * the bootloader if the confirmed candidate later crash-loops.
		 */
		result = otafleet_rollback_runtime_arm_downloaded_candidate();
		boot_trace(82U, result);
		if (result == -EEXIST) {
			/* The signed candidate is byte-identical to the confirmed image.
			 * There is no distinct crash-recovery identity to journal, but the
			 * requested reinstall must still exercise MCUboot's test swap and
			 * post-boot health confirmation.
			 */
			LOG_INF("Exact-image reinstall will use an MCUboot test swap");
		} else if (result != 0) {
			if (result == -EKEYREJECTED) {
				LOG_ERR("OTA candidate digest is quarantined");
				state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
				return otafleet_ota_durable_save(state);
			}
			LOG_ERR("Automatic rollback journal could not be armed: %d", result);
			return result;
		}
		candidate_armed_at_ms = current_time_ms();
		if (candidate_armed_at_ms < state->active_request.created_at_ms ||
		    candidate_armed_at_ms >= state->active_request.expires_at_ms) {
			(void)otafleet_rollback_runtime_disarm();
			return -ETIMEDOUT;
		}
		state->candidate_armed_at_ms = candidate_armed_at_ms;
		state->candidate_failed_at_ms = 0;
		/* Persist a backward-compatible one-way failure marker before touching
		 * the MCUboot trailer. A power cut at any later boundary therefore
		 * terminalizes the attempt instead of re-arming forever, including
		 * exact-image reinstalls that have no distinct-pair rollback journal.
		 * Reusing this schema-5 phase is intentional: a restored older image can
		 * read and report it instead of rejecting a newly invented phase.
		 */
		state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
		result = otafleet_ota_durable_save(state);
		boot_trace(83U, result);
		if (result != 0) {
			state->phase = OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED;
			return result;
		}
		/* Arm the MCUboot trailer before recording TEST_BOOT_PENDING.
		 * A power loss before the durable save will then boot the candidate
		 * without a pending transaction, which fails closed and reverts.  The
		 * inverse order can falsely commit a same-digest reinstall even though
		 * MCUboot was never armed.
		 */
		result = boot_request_upgrade(BOOT_UPGRADE_TEST);
		boot_trace(84U, result);
		if (result != 0 && result != -EALREADY) {
			(void)otafleet_rollback_runtime_disarm();
			return result;
		}
		if (result == -EALREADY) {
			/* Power loss or a retry after the trailer write can leave the
			 * exact verified candidate already armed while durable state still
			 * says ARTIFACT_VERIFIED. The digest check above makes this
			 * idempotent case safe; rejecting it strands OTA forever in phase 3.
			 */
			LOG_INF("Verified OTA candidate is already armed for test boot");
		}
		state->phase = OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING;
		result = otafleet_ota_durable_save(state);
		boot_trace(85U, result);
		if (result == 0) {
			sys_reboot(SYS_REBOOT_COLD);
		}
		/* The durable pre-arm marker remains FAILED when this save fails. Reboot
		 * immediately so the candidate observes a non-pending transaction and
		 * MCUboot reverts it; never continue with an armed trailer in-process.
		 */
		state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
		otafleet_status_led_set(OTAFLEET_STATUS_LED_ROLLBACK);
		k_sleep(K_MSEC(100));
		sys_reboot(SYS_REBOOT_COLD);
		return result;

	case OTAFLEET_OTA_PHASE_COMMITTED_PENDING_REPORT:
		result = report_and_advance(provisioning, state, "committed");
		if (result == 0 || result == -EALREADY) {
			/* A deterministic terminal event already stored by the server is
			 * authoritative after a reboot. Intermediate phases deliberately
			 * do not accept this reconciliation path.
			 */
			confirm_transaction_inventory(state);
			finish_transaction(state);
			result = otafleet_ota_durable_save(state);
			if (result == 0) {
				otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_SUCCESS);
			}
		}
		return result;

	case OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT:
		otafleet_status_led_set(OTAFLEET_STATUS_LED_ROLLBACK);
		/* A dependency-timeout state can become durable before its independent
		 * rollback-journal disarm. After MCUboot restores the old image, retry
		 * only the validated reversed-layout cleanup before reporting. Never
		 * promote the unconfirmed candidate into a recovery role.
		 */
		result = cleanup_reverted_candidate_journal(state);
		if (result != 0) {
			return result;
		}
		result = report_and_advance(provisioning, state, "boot_rejected");
		if (result == 0 || result == -EALREADY) {
			finish_transaction(state);
			result = otafleet_ota_durable_save(state);
		}
		return result;

	case OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING:
		return -EIO;

	case OTAFLEET_OTA_PHASE_IDLE:
	default:
		return 0;
	}
}

static int expire_unconfirmed_test_boot_dependency_wait(struct otafleet_ota_durable_state *state)
{
	int journal_result = 0;
	int persist_result = 0;

	if (boot_is_img_confirmed() || !otafleet_ota_test_boot_deadline_expired(
					       &test_boot_absolute_deadline, k_uptime_get())) {
		return 0;
	}

	/* Dependency loss is neither an application crash nor evidence that the
	 * candidate digest is bad. Preserve a terminal transaction state before
	 * rebooting, but deliberately do not reject or quarantine the candidate.
	 * Even if persistence fails, reboot fail-closed: the MCUboot test trailer
	 * remains authoritative and the unconfirmed image will be reverted.
	 */
	if (state->phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING) {
		state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
		persist_result = otafleet_ota_durable_save(state);
		if (persist_result != 0) {
			LOG_ERR("Test-boot dependency timeout could not be persisted: %d",
				persist_result);
		}
		/* The rollback journal is an independent CRC-protected persistence
		 * domain. A validated non-quarantining disarm lets the restored image
		 * distinguish a dependency timeout even when the durable-state write
		 * failed. If both writes fail, later reconciliation deliberately falls
		 * back to the existing fail-closed candidate rejection.
		 */
		journal_result = otafleet_rollback_runtime_mark_dependency_revert();
		if (journal_result != 0) {
			LOG_ERR("Dependency-revert journal marker could not be saved: %d",
				journal_result);
		}
	}
	otafleet_status_led_set(OTAFLEET_STATUS_LED_ROLLBACK);
	LOG_ERR("Unconfirmed image exceeded absolute dependency deadline; "
		"rebooting for MCUboot revert");
	boot_trace(86U, persist_result != 0 ? persist_result : journal_result);
	k_sleep(K_MSEC(100));
	sys_reboot(SYS_REBOOT_COLD);
	return persist_result != 0 ? persist_result
				   : (journal_result != 0 ? journal_result : -ETIMEDOUT);
}

static int watchdog_dependency_checkpoint(const char *operation)
{
	int result = expire_unconfirmed_test_boot_dependency_wait(&state);

	/* A completed dependency operation is progress even on a test image.
	 * Never extend its absolute lifetime or feed while an operation is stuck.
	 */
	return result != 0 ? result : watchdog_startup_checkpoint(operation);
}

static int reconcile_reverted_candidate_before_rearm(struct otafleet_ota_durable_state *state)
{
	bool journal_layout_is_reverted = false;
	bool secondary_matches_target = false;
	int result;

	if (!boot_is_img_confirmed() || state->phase != OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED) {
		return 0;
	}
	result = otafleet_ota_downloaded_image_matches(state, &secondary_matches_target);
	if (result != 0 || !secondary_matches_target) {
		return result;
	}
	result = otafleet_rollback_runtime_reverted_candidate_matches(&journal_layout_is_reverted);
	if (result != 0 || !journal_layout_is_reverted) {
		return result;
	}

	/* MCUboot already reverted the attempted candidate, but power failed after
	 * its trailer was armed and before TEST_BOOT_PENDING became durable. Save
	 * the terminal phase first so another reset cannot resurrect phase 3, then
	 * disarm the now-reversed rollback record without quarantining the digest.
	 */
	state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
	result = otafleet_ota_durable_save(state);
	if (result != 0) {
		return result;
	}
	result = cleanup_reverted_candidate_journal(state);
	if (result != 0) {
		LOG_ERR("Reverted candidate journal cleanup failed: %d", result);
	}
	return 0;
}

static int reconcile_factory_epoch_before_network(struct otafleet_ota_durable_state *state,
						  int durable_load_result)
{
	bool factory_epoch_pending = false;
	int result;

	/* Factory reconciliation touches three image headers, redundant rollback
	 * journals and encrypted durable settings. Each operation is bounded, but
	 * their aggregate duration may exceed the immutable MCUboot-started IWDG
	 * window on cold flash. Checkpoint only between completed operations so a
	 * blocked flash operation still causes a fail-closed hardware reset.
	 */
	runtime_probe(60U, 0);
	result = watchdog_startup_checkpoint("durable-state load");
	if (result != 0) {
		return result;
	}
	runtime_probe(61U, 0);
	result = otafleet_rollback_runtime_factory_epoch_pending(&factory_epoch_pending);
	runtime_probe(62U, result);

	if (result != 0 || !factory_epoch_pending) {
		return result != 0 ? result : durable_load_result;
	}
	result = watchdog_startup_checkpoint("factory-epoch inspection");
	if (result != 0) {
		return result;
	}
	/* Save the neutral durable state first. If power fails here, the still-set
	 * exact-pair epoch marker repeats this idempotently. Only clear the marker
	 * after every pre-factory transaction phase is durably unreachable.
	 */
	if (durable_load_result == 0) {
		/* A physical factory reflash ends only the in-flight transaction. Keep
		 * the replay cursor and last accepted identifiers so old cloud commands
		 * cannot be accepted again after reflashing the same device.
		 */
		otafleet_ota_state_reset_transaction_preserve_replay(state);
	} else {
		/* The fingerprint-bound marker was written by the authenticated factory
		 * flow after both signed images. It is the only authority allowed to
		 * rebuild an unreadable durable record; ordinary boots fail closed.
		 */
		otafleet_ota_state_reset(state);
	}
	runtime_probe(63U, 0);
	result = otafleet_ota_durable_save(state);
	runtime_probe(64U, result);
	if (result != 0) {
		return result;
	}
	result = watchdog_startup_checkpoint("factory durable-state reset");
	if (result != 0) {
		return result;
	}
	runtime_probe(65U, 0);
	result = otafleet_rollback_runtime_complete_factory_epoch();
	runtime_probe(66U, result);
	if (result != 0) {
		return result;
	}
	return watchdog_startup_checkpoint("factory-epoch completion");
}

static int reconcile_reversed_rollback_before_network(struct otafleet_ota_durable_state *state)
{
	bool journal_layout_is_reverted = false;
	int result;

	if (!boot_is_img_confirmed()) {
		return 0;
	}
	result = otafleet_rollback_runtime_reverted_candidate_matches(&journal_layout_is_reverted);
	if (result != 0 || !journal_layout_is_reverted) {
		return result;
	}
	/* Durable pre-arm/dependency failure is authoritative and must not
	 * quarantine a healthy image merely because an independent journal write
	 * was interrupted. A pending test boot is an exact rejected candidate: use
	 * the normal quarantine transition and terminalize its durable transaction.
	 * Other phases represent incomplete confirmed-image recovery and use the
	 * one-way RECOVERY_LOCKED state before networking accepts commands.
	 */
	if (state->phase == OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT ||
	    state->phase == OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED) {
		if (state->phase == OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED) {
			state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
			result = otafleet_ota_durable_save(state);
			if (result != 0) {
				return result;
			}
		}
		return cleanup_reverted_candidate_journal(state);
	}
	if (state->phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING) {
		result = otafleet_rollback_runtime_reject_candidate();
		if (result != 0) {
			return result;
		}
		state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
		return otafleet_ota_durable_save(state);
	}
	return otafleet_rollback_runtime_lock_reverted_candidate();
}

static int handle_test_boot(struct otafleet_ota_durable_state *state, bool runtime_is_healthy,
			    bool network_is_healthy, bool control_plane_is_authenticated)
{
	enum otafleet_ota_test_boot_action action;
	bool image_is_confirmed = boot_is_img_confirmed();
	bool running_image_matches_target = false;
	int result;

	boot_trace(87U, image_is_confirmed ? 1 : 0);
	if (state->phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING) {
		result = otafleet_ota_running_image_matches(state, &running_image_matches_target);
		if (result != 0) {
			return result;
		}
	}
	action = otafleet_ota_test_boot_action(image_is_confirmed,
					       state->phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING,
					       running_image_matches_target, runtime_is_healthy,
					       network_is_healthy, control_plane_is_authenticated);
	boot_trace(88U, action);
	switch (action) {
	case OTAFLEET_OTA_TEST_BOOT_NONE:
		return 0;
	case OTAFLEET_OTA_TEST_BOOT_RECORD_REJECTED:
		if (image_is_confirmed) {
			bool journal_is_disarmed = false;
			bool journal_layout_is_reverted = false;
			bool secondary_matches_target = false;

			result = otafleet_ota_downloaded_image_matches(state,
								       &secondary_matches_target);
			if (result != 0) {
				return result;
			}
			result = otafleet_rollback_runtime_is_disarmed(&journal_is_disarmed);
			if (result != 0) {
				return result;
			}
			if (!journal_is_disarmed && secondary_matches_target) {
				result = otafleet_rollback_runtime_reverted_candidate_matches(
					&journal_layout_is_reverted);
				if (result != 0) {
					return result;
				}
			}
			if (journal_is_disarmed || !secondary_matches_target ||
			    !journal_layout_is_reverted) {
				/* A physical factory reflash may preserve an interrupted
				 * durable transaction while installing a fresh fingerprint-bound
				 * journal. Terminalize that stale durable test-boot transaction
				 * without quarantining the new factory primary.
				 */
				LOG_WRN("Ignoring stale durable test-boot transaction");
				state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
				return otafleet_ota_durable_save(state);
			}
		}
		result = otafleet_rollback_runtime_reject_candidate();
		if (result != 0) {
			return result;
		}
		state->phase = OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT;
		return otafleet_ota_durable_save(state);
	case OTAFLEET_OTA_TEST_BOOT_RECORD_COMMITTED:
		state->phase = OTAFLEET_OTA_PHASE_COMMITTED_PENDING_REPORT;
		return otafleet_ota_durable_save(state);
	case OTAFLEET_OTA_TEST_BOOT_REBOOT_FOR_REVERT:
		otafleet_status_led_set(OTAFLEET_STATUS_LED_ROLLBACK);
		LOG_ERR("Unconfirmed image failed durable boot-health preconditions");
		k_sleep(K_MSEC(100));
		sys_reboot(SYS_REBOOT_COLD);
		return -EIO;
	case OTAFLEET_OTA_TEST_BOOT_CONFIRM:
		break;
	case OTAFLEET_OTA_TEST_BOOT_WAIT_FOR_DEPENDENCIES:
		return -EAGAIN;
	default:
		return -EINVAL;
	}
	result = boot_write_img_confirmed();
	boot_trace(89U, result);
	if (result == 0) {
		otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_SUCCESS);
		state->phase = OTAFLEET_OTA_PHASE_COMMITTED_PENDING_REPORT;
		result = otafleet_ota_durable_save(state);
	}
	return result;
}

static int perform_test_boot_soak(void)
{
	struct otafleet_ota_test_boot_deadline soak_deadline;

	otafleet_ota_test_boot_deadline_start(&soak_deadline, k_uptime_get(),
					      INT64_C(1000) *
						      CONFIG_OTAFLEET_TEST_BOOT_SOAK_SECONDS);

	while (!otafleet_ota_test_boot_deadline_expired(&soak_deadline, k_uptime_get())) {
		int64_t sleep_ms;

		if (otafleet_ota_test_boot_deadline_expired(&test_boot_absolute_deadline,
							    k_uptime_get())) {
			return -ETIMEDOUT;
		}
		if (!otafleet_profile_is_healthy()) {
			return -EIO;
		}
		reconcile_network_ready_from_interface();
		if (k_sem_count_get(&network_ready) == 0U) {
			/* Loss of an external dependency is not a firmware crash. Keep the
			 * image unconfirmed and require a fresh continuous soak after the
			 * network returns.
			 */
			otafleet_ota_test_boot_deadline_start(
				&soak_deadline, k_uptime_get(),
				INT64_C(1000) * CONFIG_OTAFLEET_TEST_BOOT_SOAK_SECONDS);
		}
		if (otafleet_ota_watchdog_feed() != 0) {
			return -EIO;
		}
		sleep_ms = otafleet_ota_test_boot_deadline_clamp_wait_ms(
			&soak_deadline, k_uptime_get(), INT64_C(1000));
		sleep_ms = test_boot_clamped_wait_ms(sleep_ms);
		if (sleep_ms > 0) {
			k_sleep(K_MSEC(sleep_ms));
		}
	}
	return otafleet_ota_test_boot_deadline_expired(&test_boot_absolute_deadline, k_uptime_get())
		       ? -ETIMEDOUT
		       : 0;
}

static int poll_command_with_budget(const struct otafleet_ota_provisioning *provisioning,
				    const char *cursor, size_t *response_length,
				    const int64_t *monotonic_deadline_ms)
{
	if (monotonic_deadline_ms == NULL) {
		return otafleet_ota_poll_command(provisioning, cursor, command_response,
						 sizeof(command_response), response_length);
	}
	return otafleet_ota_poll_command_with_deadline(provisioning, cursor, command_response,
						       sizeof(command_response), response_length,
						       *monotonic_deadline_ms);
}

static int poll_command_with_cursor_recovery(const struct otafleet_ota_provisioning *provisioning,
					     struct otafleet_ota_durable_state *state,
					     size_t *response_length,
					     const int64_t *monotonic_deadline_ms)
{
	int result = poll_command_with_budget(provisioning, state->cursor, response_length,
					      monotonic_deadline_ms);

	if (result != -ESTALE) {
		return result;
	}
	/* Cursor-key rotation must not strand a healthy board or discard its
	 * rollback/replay journal.  Reset only stream progress, persist it through
	 * the board's redundant durable-state backend, then retry once.
	 */
	state->cursor[0] = '\0';
	result = otafleet_ota_durable_save(state);
	if (result != 0) {
		return result;
	}
	return poll_command_with_budget(provisioning, state->cursor, response_length,
					monotonic_deadline_ms);
}

static int prove_control_plane_health(const struct otafleet_ota_provisioning *provisioning,
				      struct otafleet_ota_durable_state *state)
{
	const int64_t *monotonic_deadline_ms = NULL;
	size_t response_length = 0U;
	int result;

	if (!boot_is_img_confirmed()) {
		monotonic_deadline_ms = &test_boot_absolute_deadline.expires_at_ms;
	}
	result = poll_command_with_cursor_recovery(provisioning, state, &response_length,
						   monotonic_deadline_ms);

	if (result == -ENOMSG) {
		return 0;
	}
	if (result != 0) {
		return result;
	}
	result = otafleet_ota_parse_command_page(command_response, response_length,
						 provisioning->command_key_name,
						 provisioning->command_key_version, &page);
	memset(&page, 0, sizeof(page));
	return result;
}

static int
perform_authenticated_test_boot_soak(const struct otafleet_ota_provisioning *provisioning,
				     struct otafleet_ota_durable_state *state)
{
	int result;

	for (;;) {
		if (otafleet_ota_test_boot_deadline_expired(&test_boot_absolute_deadline,
							    k_uptime_get())) {
			return -ETIMEDOUT;
		}
		result = perform_test_boot_soak();
		if (result != 0) {
			return result;
		}
		/* Authentication at the end of the continuous soak prevents a stale
		 * pre-soak session from confirming an image after connectivity changed.
		 */
		result = prove_control_plane_health(provisioning, state);
		if (result == 0) {
			return otafleet_ota_test_boot_deadline_expired(&test_boot_absolute_deadline,
								       k_uptime_get())
				       ? -ETIMEDOUT
				       : 0;
		}
		LOG_WRN("Test image remains pending while control plane is unavailable: %d",
			result);
		if (otafleet_ota_test_boot_deadline_expired(&test_boot_absolute_deadline,
							    k_uptime_get())) {
			return -ETIMEDOUT;
		}
		recover_network(provisioning);
		watchdog_test_boot_sleep(ERROR_RETRY_INTERVAL_MS);
	}
}

static void enforce_confirmed_profile_health(void)
{
	int64_t now;

	if (!boot_is_img_confirmed()) {
		profile_health_failure_started_ms = -1;
		return;
	}
	if (otafleet_profile_is_healthy()) {
		profile_health_failure_started_ms = -1;
		return;
	}
	now = k_uptime_get();
	if (profile_health_failure_started_ms < 0) {
		profile_health_failure_started_ms = now;
		LOG_WRN("Confirmed profile health vote is not ready; starting grace period");
		return;
	}
	if (now - profile_health_failure_started_ms < PROFILE_HEALTH_FAILURE_GRACE_MS) {
		return;
	}
	/* Deliberately stop servicing the hardware watchdog. MCUboot classifies the
	 * resulting reset as a firmware fault, so a persistently unhealthy confirmed
	 * profile reaches the same bounded recovery path as a deadlock or hard fault.
	 * The grace period above is mandatory: lower-priority profile workers need an
	 * opportunity to publish their first health vote after startup, and a single
	 * transient probe failure must never be classified as a crash.
	 */
	otafleet_status_led_set(OTAFLEET_STATUS_LED_ERROR);
	LOG_ERR("Confirmed profile health vote failed; waiting for watchdog recovery");
	for (;;) {
		k_sleep(K_SECONDS(60));
	}
}

static int reboot_unconfirmed_image(const char *reason)
{
	if (boot_is_img_confirmed()) {
		return 0;
	}
	otafleet_status_led_set(OTAFLEET_STATUS_LED_ROLLBACK);
	LOG_ERR("Unconfirmed image cannot pass %s; rebooting for MCUboot revert", reason);
	k_sleep(K_MSEC(100));
	sys_reboot(SYS_REBOOT_COLD);
	return -EIO;
}

static int64_t next_stable_soak_deadline_ms(void)
{
	/* Kconfig bounds the interval to at most 86400 seconds. */
	const int64_t soak_ms = INT64_C(1000) * CONFIG_OTAFLEET_ROLLBACK_STABLE_SOAK_SECONDS;
	int64_t now_ms = k_uptime_get();

	return now_ms > INT64_MAX - soak_ms ? INT64_MAX : now_ms + soak_ms;
}

int main(void)
{
	size_t response_length;
	int64_t next_stable_soak;
	int durable_load_result = 0;
	int network_attempt_result;
	const char *network_attempt_stage = "network readiness";
	const char *startup_stage = "PSA crypto initialization";
	int result;
	uint32_t reset_cause = 0U;

	if (otafleet_runtime_probe.magic != RUNTIME_PROBE_MAGIC) {
		otafleet_runtime_probe.magic = 0U;
		otafleet_runtime_probe.boot_count = 0U;
		otafleet_runtime_probe.reset_cause = 0U;
		otafleet_runtime_probe.stage = 0U;
		otafleet_runtime_probe.result = 0;
		otafleet_runtime_probe.last_poll_result = 0;
		otafleet_runtime_probe.poll_count = 0U;
		otafleet_runtime_probe.network_timeouts = 0U;
		otafleet_runtime_probe.consecutive_network_failures = 0U;
		otafleet_runtime_probe.network_recoveries = 0U;
		otafleet_runtime_probe.device_ready = 0;
		otafleet_runtime_probe.link_up = 0;
		otafleet_runtime_probe.interface_up = 0;
		otafleet_runtime_probe.carrier_up = 0;
		otafleet_runtime_probe.dhcp_state = 0;
		otafleet_runtime_probe.dhcp_attempts = 0U;
		otafleet_runtime_probe.clock_sync_result = 0;
		otafleet_runtime_probe.last_parse_result = 0;
		otafleet_runtime_probe.last_validation_result = 0;
		otafleet_runtime_probe.magic = RUNTIME_PROBE_MAGIC;
	}
	/* This newly added field describes retries in this boot. Clear it even
	 * when RAM retains an older probe layout across a maintenance reset.
	 */
	otafleet_runtime_probe.last_phase_result = 0;
	if (otafleet_runtime_probe.boot_count < UINT32_MAX) {
		++otafleet_runtime_probe.boot_count;
	}
	boot_trace(90U, boot_is_img_confirmed() ? 1 : 0);
	result = hwinfo_get_reset_cause(&reset_cause);
	if (result != 0) {
		reset_cause = 0U;
	}
	otafleet_runtime_probe.reset_cause = reset_cause;
	runtime_probe(1U, 0);
	result = otafleet_ota_watchdog_start();
	if (result != 0) {
		LOG_ERR("Mandatory hardware watchdog failed to start: %d", result);
		k_sleep(K_SECONDS(2));
		sys_reboot(SYS_REBOOT_COLD);
		return result;
	}
	/* Start the test-image lifetime budget before storage, profile, identity or
	 * network initialization. None of those dependencies may silently extend
	 * the time for which an unconfirmed image remains running.
	 */
	if (!boot_is_img_confirmed()) {
		otafleet_ota_test_boot_deadline_start(
			&test_boot_absolute_deadline, k_uptime_get(),
			INT64_C(1000) * CONFIG_OTAFLEET_TEST_BOOT_ABSOLUTE_DEADLINE_SECONDS);
	}
	result = otafleet_rollback_runtime_initialize();
	if (result != 0) {
		LOG_ERR("Automatic rollback journal is unavailable: %d", result);
		if (boot_is_img_confirmed()) {
			/* Do not run the control plane with confirmed crash-loop recovery
			 * silently disabled. Main exits and the mandatory watchdog retries
			 * initialization from a fail-closed reset path.
			 */
			return result;
		}
		result = reboot_unconfirmed_image("rollback journal");
		if (result != 0) {
			return result;
		}
	}
	result = watchdog_startup_checkpoint("rollback journal initialization");
	if (result != 0) {
		return result;
	}
	result = otafleet_status_led_init();
	if (result != 0) {
		LOG_ERR("Status RGB initialization failed: %d", result);
	}
	result = otafleet_profile_start();
	if (result != 0) {
		LOG_ERR("Hardware profile application failed to start: %d", result);
		return result;
	}
	result = watchdog_startup_checkpoint("hardware profile initialization");
	if (result != 0) {
		return result;
	}
	result = psa_crypto_init() == PSA_SUCCESS ? 0 : -EIO;
	runtime_probe(2U, result);
	if (result == 0) {
		result = watchdog_startup_checkpoint("PSA crypto initialization");
	}
	if (result == 0) {
		startup_stage = "settings initialization";
		result = settings_subsys_init();
		runtime_probe(3U, result);
	}
	if (result == 0) {
		result = watchdog_startup_checkpoint("settings initialization");
	}
	if (result == 0) {
		startup_stage = "provisioning load";
		result = otafleet_ota_provisioning_load(&provisioning);
		runtime_probe(4U, result);
	}
	if (result == 0) {
		result = watchdog_startup_checkpoint("provisioning load");
	}
	if (result == 0) {
		startup_stage = "credential validation";
		result = otafleet_ota_credentials_validate(&provisioning);
		runtime_probe(5U, result);
	}
	if (result == 0) {
		result = watchdog_startup_checkpoint("credential validation");
	}
	if (result == 0) {
		startup_stage = "durable-state load";
		durable_load_result = otafleet_ota_durable_load(&state);
		boot_trace(91U, durable_load_result);
		runtime_probe(6U, durable_load_result);
		result = watchdog_startup_checkpoint("durable-state load");
	}
	if (result == 0) {
		startup_stage = "factory epoch reconciliation";
		result = reconcile_factory_epoch_before_network(&state, durable_load_result);
	}
	if (result == 0) {
		startup_stage = "Wi-Fi runtime initialization";
		result = otafleet_wifi_runtime_init(&provisioning,
						    boot_is_img_confirmed() &&
							    state.phase == OTAFLEET_OTA_PHASE_IDLE);
	}
	if (result != 0) {
		otafleet_status_led_set(OTAFLEET_STATUS_LED_PROVISIONING);
		LOG_ERR("OTA startup failed at %s: %d", startup_stage, result);
		result = reboot_unconfirmed_image("durable startup");
		if (result != 0) {
			return result;
		}
		for (;;) {
			(void)otafleet_ota_watchdog_feed();
			k_sleep(K_SECONDS(2));
		}
	}
	result = reconcile_reversed_rollback_before_network(&state);
	if (result != 0) {
		LOG_ERR("Reversed rollback journal reconciliation failed: %d", result);
		return result;
	}
	if (state.phase == OTAFLEET_OTA_PHASE_FAILED_PENDING_REPORT && !boot_is_img_confirmed()) {
		result = reboot_unconfirmed_image("pre-arm transaction marker");
		if (result != 0) {
			return result;
		}
	}
	net_mgmt_init_event_callback(&network_callback, network_event,
				     NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED
#if defined(CONFIG_OTAFLEET_NETWORK_WIFI)
					     | NET_EVENT_WIFI_CONNECT_RESULT |
					     NET_EVENT_WIFI_DISCONNECT_RESULT
#endif
	);
	net_mgmt_add_event_callback(&network_callback);
	otafleet_wifi_setup_init(&provisioning);
	result = configure_network(&provisioning);
	runtime_probe(7U, result);
	if (result != 0) {
		otafleet_status_led_set(OTAFLEET_STATUS_LED_ERROR);
		LOG_ERR("Provisioned network profile failed: %d", result);
		result = reboot_unconfirmed_image("network configuration");
		if (result != 0) {
			return result;
		}
		for (;;) {
			otafleet_wifi_setup_service(state.phase == OTAFLEET_OTA_PHASE_IDLE);
			otafleet_wifi_runtime_service(state.phase == OTAFLEET_OTA_PHASE_IDLE);
			(void)otafleet_ota_watchdog_feed();
			k_sleep(K_SECONDS(2));
		}
	}
	conn_mgr_mon_resend_status();
	runtime_probe_link();
	if (otafleet_ota_state_reconcile_running_version(&state, APP_VERSION_STRING)) {
		result = otafleet_ota_durable_save(&state);
		if (result != 0) {
			LOG_ERR("Running firmware version could not be persisted: %d", result);
			return result;
		}
	}
	result = reconcile_reverted_candidate_before_rearm(&state);
	if (result != 0) {
		LOG_ERR("Reverted OTA attempt could not be terminalized: %d", result);
		return result;
	}
	if (boot_is_img_confirmed() && state.phase == OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING) {
		result = handle_test_boot(&state, true, false, false);
		if (result != 0) {
			LOG_ERR("Confirmed image reconciliation failed: %d", result);
			return result;
		}
	}
	otafleet_status_led_set(OTAFLEET_STATUS_LED_NETWORK_WAIT);
	for (;;) {
		int checkpoint_result;
		network_attempt_stage = "network readiness";

		otafleet_wifi_setup_service(state.phase == OTAFLEET_OTA_PHASE_IDLE);
		otafleet_wifi_runtime_service(state.phase == OTAFLEET_OTA_PHASE_IDLE);
		result = expire_unconfirmed_test_boot_dependency_wait(&state);
		if (result != 0) {
			return result;
		}
		enforce_confirmed_profile_health();
		checkpoint_result = watchdog_dependency_checkpoint("network dependency retry");
		if (checkpoint_result != 0) {
			return checkpoint_result;
		}
		reconcile_network_ready_from_interface();
		result = k_sem_take(&network_ready,
				    K_MSEC(test_boot_clamped_wait_ms(NETWORK_WAIT_MS)));
		checkpoint_result = watchdog_dependency_checkpoint("network readiness wait");
		if (checkpoint_result != 0) {
			return checkpoint_result;
		}
		if (result == 0) {
			k_sem_give(&network_ready);
			network_attempt_stage = "DNS policy";
			result = apply_dns_policy(&provisioning);
			checkpoint_result = watchdog_dependency_checkpoint("DNS policy");
			if (checkpoint_result != 0) {
				return checkpoint_result;
			}
		}
		if (result == 0) {
			uint32_t timeout_ms =
				(uint32_t)test_boot_clamped_wait_ms(TIME_SYNC_TIMEOUT_MS);

			network_attempt_stage = "network time synchronization";
			result = synchronize_clock(&provisioning, timeout_ms);
			checkpoint_result =
				watchdog_dependency_checkpoint("network time synchronization");
			if (checkpoint_result != 0) {
				return checkpoint_result;
			}
		}
		if (result == 0) {
			network_attempt_stage = "authenticated control-plane proof";
			result = prove_control_plane_health(&provisioning, &state);
			checkpoint_result =
				watchdog_dependency_checkpoint("authenticated control-plane proof");
			if (checkpoint_result != 0) {
				return checkpoint_result;
			}
		}
		if (result == 0) {
			result = otafleet_wifi_runtime_verified();
		}
		checkpoint_result = watchdog_dependency_checkpoint("network verification");
		if (checkpoint_result != 0) {
			return checkpoint_result;
		}
		network_attempt_result = result;
		if (result == 0) {
			result = expire_unconfirmed_test_boot_dependency_wait(&state);
			if (result == 0) {
				break;
			}
			return result;
		}
		result = expire_unconfirmed_test_boot_dependency_wait(&state);
		if (result != 0) {
			return result;
		}
		++otafleet_runtime_probe.network_timeouts;
		runtime_probe_link();
		LOG_WRN("%s failed; HTTPS remains fail-closed: %d", network_attempt_stage,
			network_attempt_result);
		otafleet_status_led_set(OTAFLEET_STATUS_LED_NETWORK_WAIT);
		recover_network(&provisioning);
		watchdog_test_boot_sleep(ERROR_RETRY_INTERVAL_MS);
	}
	network_recovery_succeeded();
	otafleet_ota_recovery_set_status(state.phase, true);
	result = otafleet_ota_recovery_init(&provisioning);
	if (result != 0) {
		/* Polling remains available; new OTA admission stays blocked until
		 * the durable recovery receipt can be reconciled safely. */
		LOG_ERR("Provisioned network recovery is unavailable: %d", result);
	}
	if (!boot_is_img_confirmed()) {
		result = perform_authenticated_test_boot_soak(&provisioning, &state);
		if (result == -ETIMEDOUT) {
			return expire_unconfirmed_test_boot_dependency_wait(&state);
		}
		if (result != 0) {
			return handle_test_boot(&state, false, true, true);
		}
	}
	result = handle_test_boot(&state, otafleet_profile_is_healthy(), true, true);
	if (result != 0) {
		LOG_ERR("MCUboot health transition failed: %d", result);
		return result;
	}
	otafleet_status_led_set(OTAFLEET_STATUS_LED_READY);
	next_stable_soak = next_stable_soak_deadline_ms();

	for (;;) {
		enum otafleet_recovery_action recovery_action = OTAFLEET_RECOVERY_ACTION_NONE;

		enforce_confirmed_profile_health();
		(void)otafleet_ota_watchdog_feed();
		if (boot_is_img_confirmed() && k_uptime_get() >= next_stable_soak) {
			result = otafleet_rollback_runtime_record_stable_soak();
			if (result != 0) {
				LOG_ERR("Rollback stable-soak vote could not be saved: %d", result);
			}
			next_stable_soak = next_stable_soak_deadline_ms();
		}
		otafleet_ota_recovery_set_status(state.phase, k_sem_count_get(&network_ready) > 0U);
		if (state.phase == OTAFLEET_OTA_PHASE_IDLE) {
			otafleet_wifi_setup_service(true);
			otafleet_wifi_runtime_service(true);
			recovery_action = otafleet_ota_recovery_take_action();
		}
		if (recovery_action == OTAFLEET_RECOVERY_ACTION_REBOOT) {
			LOG_WRN("Executing authenticated recovery reboot");
			k_sleep(K_MSEC(100));
			sys_reboot(SYS_REBOOT_COLD);
		}
		if (recovery_action == OTAFLEET_RECOVERY_ACTION_ROLLBACK) {
			result = otafleet_ota_recovery_validate_target();
			if (result == 0) {
				result = otafleet_rollback_runtime_validate_manual_recovery();
			}
			if (result == 0) {
				result = boot_request_upgrade(BOOT_UPGRADE_PERMANENT);
			}
			if (result == 0) {
				int persist_result =
					otafleet_rollback_runtime_mark_manual_recovery();

				if (persist_result != 0) {
					/* The signed permanent trailer is already authoritative;
					 * continue into the one-way recovery and report degraded
					 * journal evidence after reconnect.
					 */
					LOG_ERR("Manual rollback journal could not be saved: %d",
						persist_result);
				}
				LOG_WRN("Executing authenticated MCUboot rollback");
				k_sleep(K_MSEC(100));
				sys_reboot(SYS_REBOOT_COLD);
			}
			LOG_ERR("MCUboot rollback could not be scheduled: %d", result);
		}
		runtime_probe(10U, 0);
		reconcile_network_ready_from_interface();
		if (k_sem_take(&network_ready, NETWORK_WAIT) != 0) {
			otafleet_status_led_set(OTAFLEET_STATUS_LED_NETWORK_WAIT);
			(void)otafleet_ota_watchdog_feed();
			++otafleet_runtime_probe.network_timeouts;
			runtime_probe_link();
			runtime_probe(11U, -ETIMEDOUT);
			LOG_WRN("DHCP/DNS path is not ready; retrying");
			recover_network(&provisioning);
			continue;
		}
		(void)otafleet_ota_watchdog_feed();
		k_sem_give(&network_ready);
		runtime_probe(12U, 0);
		if (state.phase != OTAFLEET_OTA_PHASE_IDLE) {
			result = resume_transaction(&provisioning, &state);
			otafleet_runtime_probe.last_phase_result = result;
			runtime_probe(31U, result);
			(void)otafleet_ota_watchdog_feed();
			if (result != 0) {
				LOG_WRN("Durable OTA phase %u will retry: %d", state.phase, result);
				recover_network(&provisioning);
				watchdog_sleep(ERROR_RETRY_INTERVAL);
			} else {
				network_recovery_succeeded();
			}
			continue;
		}

		runtime_probe_link();
		runtime_probe(20U, 0);
		int wifi_sync_result = otafleet_wifi_remote_sync(&provisioning);
		if (wifi_sync_result < 0) {
			LOG_WRN("Wi-Fi control sync failed: %d; OTA polling continues",
				wifi_sync_result);
		}
		if (wifi_sync_result == 1) {
			watchdog_sleep(K_SECONDS(3));
			continue;
		}
		if (otafleet_wifi_runtime_pending()) {
			/* Includes a configuration staged over local USB while polling.
			 * Never admit a firmware transaction ahead of the network reboot. */
			watchdog_sleep(K_SECONDS(1));
			continue;
		}
		result = poll_command_with_cursor_recovery(&provisioning, &state, &response_length,
							   NULL);
		(void)otafleet_ota_watchdog_feed();
		++otafleet_runtime_probe.poll_count;
		otafleet_runtime_probe.last_poll_result = result;
		runtime_probe(21U, result);
		if (result == -ENOMSG) {
			network_recovery_succeeded();
			otafleet_status_led_set(OTAFLEET_STATUS_LED_READY);
			watchdog_sleep(POLL_INTERVAL);
			continue;
		}
		if (result != 0) {
			otafleet_status_led_set(OTAFLEET_STATUS_LED_ERROR);
			LOG_WRN("Command poll failed: %d", result);
			recover_network(&provisioning);
			watchdog_sleep(ERROR_RETRY_INTERVAL);
			continue;
		}
		result = otafleet_ota_parse_command_page(command_response, response_length,
							 provisioning.command_key_name,
							 provisioning.command_key_version, &page);
		otafleet_runtime_probe.last_parse_result = result;
		runtime_probe(22U, result);
		if (result == 0 && !page.has_command) {
			network_recovery_succeeded();
			if (strcmp(state.cursor, page.cursor) != 0) {
				(void)snprintf(state.cursor, sizeof(state.cursor), "%s",
					       page.cursor);
				result = otafleet_ota_durable_save(&state);
			}
			watchdog_sleep(POLL_INTERVAL);
			continue;
		}
		if (result == 0) {
			result = otafleet_ota_recovery_begin_ota();
			if (result == 0) {
				result = accept_command(&provisioning, &state, &page);
				otafleet_ota_recovery_set_status(state.phase, true);
			}
			if (result == 0) {
				otafleet_status_led_set(OTAFLEET_STATUS_LED_OTA_DOWNLOADING);
			}
			runtime_probe(23U, result);
		}
		if (result == -EALREADY) {
			(void)snprintf(state.cursor, sizeof(state.cursor), "%s", page.cursor);
			result = otafleet_ota_durable_save(&state);
			runtime_probe(24U, result);
		}
		memset(&page, 0, sizeof(page));
		if (result != 0) {
			otafleet_status_led_set(OTAFLEET_STATUS_LED_ERROR);
			LOG_ERR("Invalid OTA command ignored: %d", result);
			watchdog_sleep(ERROR_RETRY_INTERVAL);
		}
	}
	return 0;
}
