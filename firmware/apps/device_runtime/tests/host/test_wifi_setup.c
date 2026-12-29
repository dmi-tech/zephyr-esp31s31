/* SPDX-License-Identifier: Apache-2.0 */
#include <network/ota_wifi_setup.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int form(const char *suffix, struct otafleet_wifi_setup_form *parsed)
{
	char input[1200];
	snprintf(input, sizeof(input),
		 "code=0123456789abcdef0123456789abcdef&nonce="
		 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef&%s",
		 suffix);
	return otafleet_wifi_setup_parse_form(input, parsed);
}

static int headers(const char *input, bool *post, size_t *size)
{
	char copy[2049];
	assert(strlen(input) < sizeof(copy));
	strcpy(copy, input);
	return otafleet_wifi_setup_parse_headers(copy, "10.42.7.1", post, size);
}

int main(void)
{
	struct otafleet_wifi_setup_form parsed;
	bool post;
	size_t length;
	char request[] = "GET / HTTP/1.1\r\nHost: 10.42.7.1";
	assert(otafleet_wifi_setup_parse_form(NULL, &parsed));
	assert(otafleet_wifi_setup_parse_form(request, NULL));
	assert(otafleet_wifi_setup_parse_headers(NULL, "10.42.7.1", &post, &length));
	assert(otafleet_wifi_setup_parse_headers(request, NULL, &post, &length));
	assert(otafleet_wifi_setup_parse_headers(request, "10.42.7.1", NULL, &length));
	assert(otafleet_wifi_setup_parse_headers(request, "10.42.7.1", &post, NULL));
	assert(!otafleet_wifi_setup_equal(NULL, "abcd", 4));
	assert(!otafleet_wifi_setup_equal("abcd", NULL, 4));
	char pin_form[] = "code=001234&nonce="
			  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef&"
			  "revision=0&ssid=test&psk=test1234&dns=&dns_fallback=";
	assert(!otafleet_wifi_setup_parse_form(pin_form, &parsed));
	assert(!strcmp(parsed.code, "001234"));
	for (size_t i = 6; i < sizeof(parsed.code); ++i) {
		assert(parsed.code[i] == 0);
	}
	assert(otafleet_wifi_setup_code_valid(parsed.code));
	const char *input = otafleet_wifi_setup_code_input(parsed.code);
	assert(input && strstr(input, "inputmode=numeric") && strstr(input, "maxlength=6"));
	assert(!strstr(input, parsed.code)); /* never send the actual PIN in HTML */
	char pin[33] = "001235";
	assert(!otafleet_wifi_setup_equal(parsed.code, pin, sizeof(pin)));
	const char *invalid_codes[] = {"",
				       "12345",
				       "1234567",
				       "12ab56",
				       "12 456",
				       "gggggggggggggggggggggggggggggggg",
				       "123456789012345678901234567890123"};
	for (size_t i = 0; i < sizeof(invalid_codes) / sizeof(invalid_codes[0]); ++i) {
		char invalid[34] = {0};
		strcpy(invalid, invalid_codes[i]);
		assert(!otafleet_wifi_setup_code_valid(invalid));
		assert(otafleet_wifi_setup_code_input(invalid) == NULL);
	}
	assert(!otafleet_wifi_setup_code_valid(NULL));
	memset(pin, 0, sizeof(pin));
	memcpy(pin, "001234", 6);
	pin[32] = '1';
	assert(!otafleet_wifi_setup_code_valid(pin));
	memset(pin, '1', sizeof(pin));
	assert(!otafleet_wifi_setup_code_valid(pin));
	assert(!form("revision=7&ssid=My+WiFi%26Lab&psk=pass%2Bword&dns=&dns_fallback=", &parsed));
	assert(otafleet_wifi_setup_code_valid(parsed.code));
	assert(strstr(otafleet_wifi_setup_code_input(parsed.code), "maxlength=32"));
	assert(parsed.revision == 7 && !strcmp(parsed.profile.ssid, "My WiFi&Lab"));
	assert(parsed.profile.psk_length == 9 && !memcmp(parsed.profile.psk, "pass+word", 9));
	assert(!form("revision=8&ssid=12345678901234567890123456789012&psk=12345678&dns=1.1.1.1&"
		     "dns_fallback=8.8.8.8",
		     &parsed));
	assert(parsed.profile.ssid[32] == '\0');
	assert(!strcmp(parsed.profile.ssid, "12345678901234567890123456789012"));
	assert(!strcmp(parsed.profile.dns, "1.1.1.1"));
	assert(!strcmp(parsed.profile.dns_fallback, "8.8.8.8"));
	const char *bad[] = {
		"revision=1&ssid=x&psk=12345678&dns=", /* missing explicit field */
		"revision=1&ssid=x&psk=12345678&dns=&dns_fallback=&ssid=y",
		"revision=1&ssid=x&psk=12345678&dns=&dns_fallback=&extra=y",
		"revision=1&ssid=x&psk=12345678&dns=&dns_fallback=&",
		"revision=-1&ssid=x&psk=12345678&dns=&dns_fallback=",
		"revision=4294967296&ssid=x&psk=12345678&dns=&dns_fallback=",
		"revision=&ssid=x&psk=12345678&dns=&dns_fallback=",
		"revision=1&ssid=x%00y&psk=12345678&dns=&dns_fallback=",
		"revision=1&ssid=x%0Ay&psk=12345678&dns=&dns_fallback=",
		"revision=1&ssid=x%&psk=12345678&dns=&dns_fallback=",
		"revision=1&ssid=x%GG&psk=12345678&dns=&dns_fallback=",
		"revision=1&ssid=x&psk=short&dns=&dns_fallback=",
		"revision=1&ssid=&psk=12345678&dns=&dns_fallback=",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
		assert(form(bad[i], &parsed));
	}
	assert(otafleet_wifi_setup_equal("abcd", "abcd", 4));
	assert(!otafleet_wifi_setup_equal("abcd", "abce", 4));
	assert(!headers("GET / HTTP/1.1\r\nHost: 10.42.7.1", &post, &length) && !post && !length);
	const char *valid =
		"POST /v1/wifi HTTP/1.1\r\nHost: 10.42.7.1\r\nOrigin: https://10.42.7.1\r\n"
		"Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 100";
	assert(!headers(valid, &post, &length) && post && length == 100);
	char duplicate[1024];
	const char *extra[] = {"Host: 10.42.7.1",      "Origin: https://10.42.7.1",
			       "Content-Length: 100",  "Transfer-Encoding: chunked",
			       "Expect: 100-continue", " folded: value"};
	for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); ++i) {
		snprintf(duplicate, sizeof(duplicate), "%s\r\n%s", valid, extra[i]);
		assert(headers(duplicate, &post, &length));
	}
	const char *bad_headers[] = {
		"POST /v1/wifi HTTP/1.1\r\nHost: 10.42.7.1", /* no browser Origin */
		"GET / HTTP/1.1\r\nHost: attacker.example",
		"GET / HTTP/1.1\r\nHost: 10.42.7.1\r\nOrigin: http://10.42.7.1",
		"GET / HTTP/1.1\r\nHost: 10.42.7.1\r\nContent-Length: 1",
		"GET / HTTP/1.1\r\nHost: 10.42.7.1\r\nContent-Length: 9999999999999999",
		"GET / HTTP/1.1\r\nHost: 10.42.7.1\r\nContent-Length: -1",
		"GET /?ssid=secret HTTP/1.1\r\nHost: 10.42.7.1",
		"GET http://10.42.7.1/ HTTP/1.1\r\nHost: 10.42.7.1",
	};
	for (size_t i = 0; i < sizeof(bad_headers) / sizeof(bad_headers[0]); ++i) {
		assert(headers(bad_headers[i], &post, &length));
	}
	puts("Local HTTPS setup parser/security tests passed");
	return 0;
}
