/* SPDX-License-Identifier: Apache-2.0 */

#ifndef OTAFLEET_ESP32S3_NETWORK_TIME_H_
#define OTAFLEET_ESP32S3_NETWORK_TIME_H_

#include <stdint.h>
#include <zephyr/net/sntp.h>

/* Direct-device uplinks are IPv4-only. Resolve and try every A record within
 * one total deadline so DNS answer ordering cannot prevent TLS bootstrap.
 */
int otafleet_network_time_sync_ipv4(const char *host, uint32_t timeout_ms,
				    struct sntp_time *network_time);

#endif /* OTAFLEET_ESP32S3_NETWORK_TIME_H_ */
