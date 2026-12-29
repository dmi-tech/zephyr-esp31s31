/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_WIFI_SETUP_H_
#define OTAFLEET_ESP32S3_WIFI_SETUP_H_
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <ota_wifi_config.h>

#define OTAFLEET_WIFI_SETUP_UID UINT64_C(0x0e0a0006)
#define OTAFLEET_WIFI_SETUP_TAG 25006
struct otafleet_wifi_setup_record {
	char magic[8], tenant[37], executor[37], ssid[33], password[33], code[33];
	char address[16], netmask[16], pool[16];
	uint8_t cert_size[2], key_size[2], cert[1536], key[1536];
};
struct otafleet_wifi_setup_form {
	char code[33], nonce[65];
	uint32_t revision;
	struct otafleet_wifi_profile profile;
};
/* Portable parser: modifies and zeroizes input in the caller, never logs it. */
int otafleet_wifi_setup_parse_form(char *body, struct otafleet_wifi_setup_form *form);
int otafleet_wifi_setup_parse_headers(char *headers, const char *address, bool *post,
				      size_t *length);
bool otafleet_wifi_setup_equal(const char *a, const char *b, size_t length);
bool otafleet_wifi_setup_password_valid(const char password[33]);
bool otafleet_wifi_setup_code_valid(const char code[33]);
const char *otafleet_wifi_setup_code_input(const char code[33]);

#if defined(CONFIG_OTAFLEET_WIFI_SOFTAP_SETUP)
void otafleet_wifi_setup_init(const struct otafleet_ota_provisioning *provisioning);
void otafleet_wifi_setup_service(bool idle);
int otafleet_wifi_setup_upload(uint32_t offset, const uint8_t session[16], const uint8_t *data,
			       size_t length, uint32_t *next_offset);
#else
static inline void otafleet_wifi_setup_init(const struct otafleet_ota_provisioning *p)
{
	(void)p;
}
static inline void otafleet_wifi_setup_service(bool idle)
{
	(void)idle;
}
#endif
#endif
