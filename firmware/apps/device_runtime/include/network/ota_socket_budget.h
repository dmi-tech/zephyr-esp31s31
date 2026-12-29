/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_SOCKET_BUDGET_H
#define OTAFLEET_ESP32S3_OTA_SOCKET_BUDGET_H

/* The socket-service dispatcher reserves one wakeup eventfd in addition to
 * every declared DNS/DHCP service descriptor, even before the AP is opened.
 * Additional socket services require their own descriptor budget as well.
 */
#define OTAFLEET_WIFI_SETUP_POLL_MINIMUM(dns_slots, dhcp_slots) (1U + (dns_slots) + (dhcp_slots))

#endif
