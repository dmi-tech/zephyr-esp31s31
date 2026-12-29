/* SPDX-License-Identifier: Apache-2.0 */
/* The OTA runtime owns Wi-Fi. Dashboard never connects, scans, or reads PSKs. */
#include <network/wifi_manager.h>
#include <stdio.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/wifi_mgmt.h>

int wifi_manager_scan_json(char *buffer, size_t size)
{
	int length = snprintf(buffer, size,
			      "{\"wifi\":[],\"available\":false,\"status\":\"unsupported\","
			      "\"message\":\"Use protected Wi-Fi setup\"}");
	return length < 0 || (size_t)length >= size ? -ENOSPC : length;
}

bool wifi_manager_is_sta_connected(void)
{
	struct net_if *iface = net_if_get_wifi_sta();
	return iface != NULL && net_if_is_up(iface) && net_if_is_carrier_ok(iface) &&
	       net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED) != NULL;
}

void wifi_manager_get_sta_ipv4(char *buffer, size_t size)
{
	struct net_if *iface = net_if_get_wifi_sta();
	struct net_in_addr *address =
		iface == NULL ? NULL : net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	if (address == NULL || net_addr_ntop(AF_INET, address, buffer, size) == NULL) {
		(void)snprintf(buffer, size, "0.0.0.0");
	}
}
