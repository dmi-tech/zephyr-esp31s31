/* SPDX-License-Identifier: Apache-2.0 */

#include <dns_resolver.h>

#include <errno.h>

int otafleet_dns_resolve_ipv4(const char *host, const char *service,
			      struct zsock_addrinfo **addresses)
{
	struct zsock_addrinfo hints = {
		.ai_family = AF_INET,
		.ai_socktype = SOCK_STREAM,
	};
	int result;

	if (host == NULL || host[0] == '\0' || service == NULL || service[0] == '\0' ||
	    addresses == NULL) {
		return -EINVAL;
	}
	*addresses = NULL;
	result = zsock_getaddrinfo(host, service, &hints, addresses);
	if (result != 0 || *addresses == NULL) {
		otafleet_dns_release(*addresses);
		*addresses = NULL;
		return -EHOSTUNREACH;
	}
	return 0;
}

void otafleet_dns_release(struct zsock_addrinfo *addresses)
{
	if (addresses != NULL) {
		zsock_freeaddrinfo(addresses);
	}
}
