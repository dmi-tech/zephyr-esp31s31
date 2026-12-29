/* SPDX-License-Identifier: Apache-2.0 */
#include <dashboard/dashboard_policy.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

bool dashboard_request_allowed(const char *method)
{
	return method != NULL && strcmp(method, "GET") == 0;
}

static int escape_json(char *out, size_t size, const char *source)
{
	size_t used = 0;
	for (const unsigned char *p = (const unsigned char *)source; *p; ++p) {
		size_t needed = *p < 0x20 ? 6 : (*p == '"' || *p == '\\' ? 2 : 1);
		if (needed >= size - used) {
			return -ENOSPC;
		}
		if (*p < 0x20) {
			(void)snprintf(out + used, size - used, "\\u%04x", *p);
		} else if (needed == 2) {
			out[used] = '\\';
			out[used + 1] = (char)*p;
		} else {
			out[used] = (char)*p;
		}
		used += needed;
	}
	out[used] = 0;
	return 0;
}

int dashboard_status_json(char *out, size_t size, const char *model, int64_t uptime_ms,
			  bool connected, const char *ipv4)
{
	char escaped_model[192], escaped_ip[96];
	if (out == NULL || size == 0 || model == NULL || ipv4 == NULL) {
		return -EINVAL;
	}
	if (escape_json(escaped_model, sizeof(escaped_model), model) ||
	    escape_json(escaped_ip, sizeof(escaped_ip), ipv4)) {
		return -ENOSPC;
	}
	int length = snprintf(out, size,
			      "{\"status\":\"ok\",\"model\":\"%s\",\"uptime_ms\":%" PRId64 ","
			      "\"sta\":{\"connected\":%s,\"ip\":\"%s\"},"
			      "\"capabilities\":{\"read_only\":true,"
			      "\"wifi_configuration\":\"protected-setup\","
			      "\"firmware_update\":\"otafleet-console\"}}",
			      escaped_model, uptime_ms, connected ? "true" : "false", escaped_ip);
	return length < 0 || (size_t)length >= size ? -ENOSPC : length;
}

bool dashboard_health_fresh(bool started, int64_t now, int64_t last_success, int64_t max_age)
{
	return started && last_success > 0 && now >= last_success && now - last_success <= max_age;
}
