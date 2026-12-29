/* SPDX-License-Identifier: Apache-2.0 */

#include <otafleet_network_time.h>

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>

int otafleet_network_time_sync_ipv4(const char *host, uint32_t timeout_ms,
				    struct sntp_time *network_time)
{
	struct zsock_addrinfo hints = {
		.ai_family = AF_INET,
		.ai_socktype = SOCK_DGRAM,
		.ai_protocol = IPPROTO_UDP,
	};
	struct zsock_addrinfo *addresses = NULL;
	struct zsock_addrinfo *candidate;
	int64_t deadline;
	size_t candidate_count = 0U;
	size_t candidate_index = 0U;
	int result = -EHOSTUNREACH;

	if (host == NULL || host[0] == '\0' || network_time == NULL) {
		return -EINVAL;
	}
	if (timeout_ms == 0U) {
		return -ETIMEDOUT;
	}
	result = zsock_getaddrinfo(host, "123", &hints, &addresses);
	if (result != 0 || addresses == NULL) {
		if (addresses != NULL) {
			zsock_freeaddrinfo(addresses);
		}
		return -EHOSTUNREACH;
	}
	for (candidate = addresses; candidate != NULL; candidate = candidate->ai_next) {
		if (candidate->ai_family == AF_INET && candidate->ai_addr != NULL) {
			if (candidate_count == SIZE_MAX) {
				zsock_freeaddrinfo(addresses);
				return -EOVERFLOW;
			}
			candidate_count++;
		}
	}
	if (candidate_count == 0U) {
		zsock_freeaddrinfo(addresses);
		return -EHOSTUNREACH;
	}
	int64_t started_ms = k_uptime_get();
	if (started_ms > INT64_MAX - (int64_t)timeout_ms) {
		zsock_freeaddrinfo(addresses);
		return -EOVERFLOW;
	}
	deadline = started_ms + (int64_t)timeout_ms;
	for (candidate = addresses; candidate != NULL; candidate = candidate->ai_next) {
		int64_t remaining_ms;
		size_t remaining_candidates;
		uint32_t candidate_timeout_ms;

		if (candidate->ai_family != AF_INET || candidate->ai_addr == NULL) {
			continue;
		}
		remaining_ms = deadline - k_uptime_get();
		if (remaining_ms <= 0) {
			result = -ETIMEDOUT;
			break;
		}
		if (candidate_index >= candidate_count) {
			result = -EPROTO;
			break;
		}
		remaining_candidates = candidate_count - candidate_index;
		candidate_index++;
		uint64_t candidate_share_ms =
			(uint64_t)remaining_ms / (uint64_t)remaining_candidates;
		if (candidate_share_ms > UINT32_MAX) {
			result = -EOVERFLOW;
			break;
		}
		candidate_timeout_ms = (uint32_t)candidate_share_ms;
		if (candidate_timeout_ms == 0U) {
			candidate_timeout_ms = 1U;
		}
		result =
			sntp_simple_addr((struct net_sockaddr *)candidate->ai_addr,
					 candidate->ai_addrlen, candidate_timeout_ms, network_time);
		if (result == 0) {
			break;
		}
	}
	zsock_freeaddrinfo(addresses);
	return result;
}
