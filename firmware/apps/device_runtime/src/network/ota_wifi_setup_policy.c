/* SPDX-License-Identifier: Apache-2.0 */
#include <network/ota_wifi_setup.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

bool otafleet_wifi_setup_password_valid(const char password[33])
{
	if (password == NULL) {
		return false;
	}
	size_t length = 0;
	while (length < 33 && password[length]) {
		unsigned char c = (unsigned char)password[length++];
		if (c < 32 || c > 126) {
			return false;
		}
	}
	if (length < 8 || length > 32) {
		return false;
	}
	for (size_t i = length; i < 33; ++i) {
		if (password[i]) {
			return false;
		}
	}
	return true;
}

bool otafleet_wifi_setup_code_valid(const char code[33])
{
	if (code == NULL) {
		return false;
	}
	size_t length = 0;
	while (length < 33 && code[length]) {
		++length;
	}
	if (length != 6 && length != 32) {
		return false;
	}
	for (size_t i = 0; i < length; ++i) {
		bool digit = code[i] >= '0' && code[i] <= '9';
		bool hex_letter = length == 32 && code[i] >= 'a' && code[i] <= 'f';
		if (!digit && !hex_letter) {
			return false;
		}
	}
	for (size_t i = length; i < 33; ++i) {
		if (code[i]) {
			return false;
		}
	}
	return true;
}

const char *otafleet_wifi_setup_code_input(const char code[33])
{
	if (!otafleet_wifi_setup_code_valid(code)) {
		return NULL;
	}
	/* Render only input constraints, never inject the secret into the HTML. */
	if (strlen(code) == 6) {
		return "<label for=code>PIN (6 digits)</label><input id=code name=code "
		       "type=password inputmode=numeric pattern=\"[0-9]{6}\" minlength=6 "
		       "maxlength=6 "
		       "required autocomplete=off placeholder=\"6 digits from your setup card\">";
	}
	return "<label for=code>Device setup code</label><input id=code name=code "
	       "type=password minlength=32 maxlength=32 pattern=\"[0-9a-f]{32}\" required "
	       "autocomplete=off autocapitalize=none spellcheck=false>";
}

int otafleet_wifi_setup_parse_headers(char *headers, const char *address, bool *post,
				      size_t *length)
{
	char origin[40], host_port[24], origin_port[44];
	bool host = false, have_origin = false, type = false, have_length = false;
	if (!headers || !address || !post || !length) {
		return -EINVAL;
	}
	*length = 0;
	if (strlen(headers) > 2048 || strlen(address) > 15) {
		return -EINVAL;
	}
	snprintf(origin, sizeof(origin), "https://%s", address);
	snprintf(origin_port, sizeof(origin_port), "https://%s:443", address);
	snprintf(host_port, sizeof(host_port), "%s:443", address);
	char *line = strstr(headers, "\r\n");
	if (line == NULL) {
		return -EINVAL;
	}
	*line = 0;
	line += 2;
	*post = !strcmp(headers, "POST /v1/wifi HTTP/1.1");
	if (!*post && strcmp(headers, "GET / HTTP/1.1")) {
		return -EINVAL;
	}
	while (*line) {
		char *next = strstr(line, "\r\n");
		if (next != NULL) {
			*next = 0;
			next += 2;
		}
		char *value = strchr(line, ':');
		if (!value || value == line) {
			return -EINVAL;
		}
		*value++ = 0;
		for (const char *p = line; *p; ++p) {
			if ((unsigned char)*p <= 32 || (unsigned char)*p >= 127) {
				return -EINVAL;
			}
		}
		while (*value == ' ') {
			++value;
		}
		for (const char *p = value; *p; ++p) {
			if ((unsigned char)*p < 32 || (unsigned char)*p == 127) {
				return -EINVAL;
			}
		}
		if (!strcasecmp(line, "Host")) {
			if (host || (strcmp(value, address) && strcmp(value, host_port))) {
				return -EINVAL;
			}
			host = true;
		} else if (!strcasecmp(line, "Origin")) {
			if (have_origin || (strcmp(value, origin) && strcmp(value, origin_port))) {
				return -EINVAL;
			}
			have_origin = true;
		} else if (!strcasecmp(line, "Content-Type")) {
			if (type || strcmp(value, "application/x-www-form-urlencoded")) {
				return -EINVAL;
			}
			type = true;
		} else if (!strcasecmp(line, "Content-Length")) {
			if (have_length || !*value) {
				return -EINVAL;
			}
			have_length = true;
			for (; *value; ++value) {
				if (*value < '0' || *value > '9' || *length > 1024) {
					return -EINVAL;
				}
				*length = *length * 10U + (*value - '0');
			}
			if (*length > 1024) {
				return -EINVAL;
			}
		} else if (!strcasecmp(line, "Transfer-Encoding") || !strcasecmp(line, "Expect")) {
			return -EINVAL;
		}
		if (next == NULL) {
			break;
		}
		line = next;
	}
	return !host || (*post && (!have_origin || !type || !have_length)) || (!*post && *length)
		       ? -EINVAL
		       : 0;
}

bool otafleet_wifi_setup_equal(const char *a, const char *b, size_t length)
{
	if (!a || !b) {
		return false;
	}
	volatile unsigned int difference = 0;
	for (size_t i = 0; i < length; ++i) {
		difference |= (unsigned char)a[i] ^ (unsigned char)b[i];
	}
	return difference == 0;
}

static int hex(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static int decode(char *value)
{
	char *out = value;
	for (char *in = value; *in; ++in) {
		unsigned char c = (unsigned char)*in;
		if (c == '%') {
			if (!in[1] || !in[2] || hex(in[1]) < 0 || hex(in[2]) < 0) {
				return -EINVAL;
			}
			c = (unsigned char)((hex(in[1]) << 4) | hex(in[2]));
			in += 2;
		} else if (c == '+') {
			c = ' ';
		}
		if (c < 32 || c == 127) {
			return -EINVAL;
		}
		*out++ = (char)c;
	}
	*out = 0;
	return 0;
}

static int copy_form_field(char *destination, size_t destination_size, const char *source)
{
	size_t source_length = 0U;

	if (destination == NULL || source == NULL || destination_size == 0U) {
		return -EINVAL;
	}

	while (source_length < destination_size && source[source_length] != '\0') {
		source_length++;
	}
	if (source_length == destination_size) {
		return -ENOSPC;
	}

	memcpy(destination, source, source_length + 1U);
	return 0;
}

int otafleet_wifi_setup_parse_form(char *body, struct otafleet_wifi_setup_form *form)
{
	const char *names[] = {"code", "nonce", "revision", "ssid", "psk", "dns", "dns_fallback"};
	char *values[7] = {0};
	unsigned int seen = 0;
	if (!body || !form) {
		return -EINVAL;
	}
	memset(form, 0, sizeof(*form));
	if (!*body || strlen(body) > 1024) {
		return -EINVAL;
	}
	while (*body) {
		char *next = strchr(body, '&');
		if (next != NULL) {
			*next++ = 0;
			if (!*next) {
				return -EINVAL;
			}
		}
		char *value = strchr(body, '=');
		if (value == NULL) {
			return -EINVAL;
		}
		*value++ = 0;
		unsigned int index;
		for (index = 0; index < 7; ++index) {
			if (!strcmp(body, names[index])) {
				break;
			}
		}
		if (index == 7 || (seen & (1U << index)) || decode(value)) {
			return -EINVAL;
		}
		seen |= 1U << index;
		values[index] = value;
		if (next == NULL) {
			break;
		}
		body = next;
	}
	if (seen != 127 || (strlen(values[0]) != 6 && strlen(values[0]) != 32) ||
	    strlen(values[1]) != 64 || !*values[2] || strlen(values[3]) < 1 ||
	    strlen(values[3]) > 32 || strlen(values[4]) < 8 || strlen(values[4]) > 63 ||
	    strlen(values[5]) > 15 || strlen(values[6]) > 15) {
		return -EINVAL;
	}
	for (const char *p = values[2]; *p; ++p) {
		if (*p < '0' || *p > '9' || form->revision > (UINT32_MAX - (*p - '0')) / 10U) {
			return -EINVAL;
		}
		form->revision = form->revision * 10U + (*p - '0');
	}
	int result = copy_form_field(form->code, sizeof(form->code), values[0]);
	if (result != 0) {
		return result;
	}
	if (!otafleet_wifi_setup_code_valid(form->code)) {
		return -EINVAL;
	}
	memcpy(form->nonce, values[1], 65);
	result = copy_form_field(form->profile.ssid, sizeof(form->profile.ssid), values[3]);
	if (result != 0) {
		return result;
	}
	form->profile.psk_length = (uint8_t)strlen(values[4]);
	memcpy(form->profile.psk, values[4], form->profile.psk_length);
	result = copy_form_field(form->profile.dns, sizeof(form->profile.dns), values[5]);
	if (result != 0) {
		return result;
	}
	result = copy_form_field(form->profile.dns_fallback, sizeof(form->profile.dns_fallback),
				 values[6]);
	if (result != 0) {
		return result;
	}
	return 0;
}
