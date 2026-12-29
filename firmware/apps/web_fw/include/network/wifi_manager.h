/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_WEB_FW_NETWORK_WIFI_MANAGER_H_
#define OTAFLEET_ESP32S3_WEB_FW_NETWORK_WIFI_MANAGER_H_

#include <stdbool.h>
#include <stddef.h>

int wifi_manager_scan_json(char *buffer, size_t buffer_size);
bool wifi_manager_is_sta_connected(void);
void wifi_manager_get_sta_ipv4(char *buffer, size_t buffer_size);

#endif
