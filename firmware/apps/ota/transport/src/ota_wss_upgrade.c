/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wss_upgrade.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>

static unsigned char lower(unsigned char c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}
static bool equal(const char *s, size_t n, const char *literal, bool insensitive)
{
	if (strlen(literal) != n) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (insensitive ? lower(s[i]) != lower(literal[i]) : s[i] != literal[i]) {
			return false;
		}
	}
	return true;
}
static bool upgrade_token(const char *s, size_t n)
{
	while (n != 0) {
		size_t end = 0;
		while (end < n && s[end] != ',') {
			end++;
		}
		size_t first = 0, last = end;
		while (first < last && (s[first] == ' ' || s[first] == '\t')) {
			first++;
		}
		while (last > first && (s[last - 1] == ' ' || s[last - 1] == '\t')) {
			last--;
		}
		if (equal(s + first, last - first, "upgrade", true)) {
			return true;
		}
		if (end == n) {
			break;
		}
		s += end + 1;
		n -= end + 1;
	}
	return false;
}

int otafleet_wss_validate_host(const char *host)
{
	if (host == NULL) {
		return -EINVAL;
	}
	size_t label = 0, total = 0;
	for (; host[total] != 0; total++) {
		unsigned char c = lower(host[total]);
		if (total >= 253) {
			return -EINVAL;
		}
		if (c == '.') {
			if (label == 0 || host[total - 1] == '-') {
				return -EINVAL;
			}
			label = 0;
			continue;
		}
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		      (c == '-' && label > 0))) {
			return -EINVAL;
		}
		if (++label > 63) {
			return -EINVAL;
		}
	}
	return label > 0 && host[total - 1] != '-' ? 0 : -EINVAL;
}

int otafleet_wss_validate_upgrade(const char *headers, size_t length, const char *expected_accept)
{
	if (headers == NULL || expected_accept == NULL || strlen(expected_accept) != 28 ||
	    length < 16 || length > OTAFLEET_WSS_HEADER_LIMIT ||
	    memchr(headers, 0, length) != NULL || memcmp(headers, "HTTP/1.1 101 ", 13) != 0 ||
	    memcmp(headers + length - 4, "\r\n\r\n", 4) != 0) {
		return -EPROTO;
	}
	size_t offset = 0;
	while (offset + 1 < length && !(headers[offset] == '\r' && headers[offset + 1] == '\n')) {
		offset++;
	}
	offset += 2;
	unsigned int seen = 0;
	while (offset < length - 2) {
		size_t end = offset;
		while (end + 1 < length && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
			end++;
		}
		const char *line = headers + offset;
		size_t size = end - offset;
		const char *colon = memchr(line, ':', size);
		if (colon == NULL || colon == line || line[0] == ' ' || line[0] == '\t') {
			return -EPROTO;
		}
		size_t name = (size_t)(colon - line);
		const char *value = colon + 1;
		size_t n = size - name - 1;
		while (n && (*value == ' ' || *value == '\t')) {
			value++;
			n--;
		}
		while (n && (value[n - 1] == ' ' || value[n - 1] == '\t')) {
			n--;
		}
		unsigned int bit = 0;
		bool valid = true;
		if (equal(line, name, "upgrade", true)) {
			bit = 1;
			valid = equal(value, n, "websocket", true);
		} else if (equal(line, name, "connection", true)) {
			bit = 2;
			valid = upgrade_token(value, n);
		} else if (equal(line, name, "sec-websocket-accept", true)) {
			bit = 4;
			valid = equal(value, n, expected_accept, false);
		} else if (equal(line, name, "sec-websocket-protocol", true)) {
			bit = 8;
			valid = equal(value, n, OTAFLEET_WSS_PROTOCOL, false);
		} else if (equal(line, name, "sec-websocket-extensions", true) ||
			   equal(line, name, "content-length", true) ||
			   equal(line, name, "transfer-encoding", true)) {
			return -EPROTO;
		}
		if (!valid || (seen & bit) != 0) {
			return -EPROTO;
		}
		seen |= bit;
		offset = end + 2;
	}
	return seen == 15 && offset == length - 2 ? 0 : -EPROTO;
}
