/* SPDX-License-Identifier: Apache-2.0 */

#ifndef OTAFLEET_ESP32S3_DNS_RESOLVER_H_
#define OTAFLEET_ESP32S3_DNS_RESOLVER_H_

#include <zephyr/net/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

int otafleet_dns_resolve_ipv4(const char *host, const char *service,
			      struct zsock_addrinfo **addresses);
void otafleet_dns_release(struct zsock_addrinfo *addresses);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_DNS_RESOLVER_H_ */
