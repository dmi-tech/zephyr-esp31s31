/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_PROVISIONING_H_
#define OTAFLEET_ESP32S3_OTA_PROVISIONING_H_

#include <stdbool.h>
#include <stdint.h>

#include <ota_durable_state.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTAFLEET_CONTROL_HOST_MAX       128U
#define OTAFLEET_CONTROL_PORT_MAX       6U
#define OTAFLEET_NETWORK_MODE_MAX       8U
#define OTAFLEET_NETWORK_LINK_MAX       9U
#define OTAFLEET_WIFI_SSID_MAX          32U
#define OTAFLEET_WIFI_PSK_MAX           63U
#define OTAFLEET_IPV4_TEXT_MAX          16U
#define OTAFLEET_IPV4_CIDR_MAX          19U
#define OTAFLEET_WIFI_CREDENTIAL_UID    UINT64_C(0x0e0a0003)
#define OTAFLEET_WIFI_CREDENTIAL_MAGIC  UINT32_C(0x57494649)
#define OTAFLEET_WIFI_CREDENTIAL_SCHEMA 1U

struct otafleet_wifi_credential_record {
	uint32_t magic;
	uint16_t schema;
	uint8_t psk_length;
	uint8_t reserved;
	uint8_t psk[OTAFLEET_WIFI_PSK_MAX];
};

struct otafleet_ota_provisioning {
	char control_host[OTAFLEET_CONTROL_HOST_MAX];
	char control_port[OTAFLEET_CONTROL_PORT_MAX];
	/* Empty selects direct mTLS; otherwise tunnel control mTLS via this WSS host. */
	char control_relay_host[OTAFLEET_CONTROL_HOST_MAX];
	char artifact_host[OTAFLEET_CONTROL_HOST_MAX];
	char time_host[OTAFLEET_CONTROL_HOST_MAX];
	char network_link[OTAFLEET_NETWORK_LINK_MAX];
	char network_mode[OTAFLEET_NETWORK_MODE_MAX];
	char wifi_ssid[OTAFLEET_WIFI_SSID_MAX + 1U];
	uint8_t wifi_psk[OTAFLEET_WIFI_PSK_MAX];
	uint8_t wifi_psk_length;
	char dns_override[OTAFLEET_IPV4_TEXT_MAX];
	char dns_fallback[OTAFLEET_IPV4_TEXT_MAX];
	char static_ipv4[OTAFLEET_IPV4_TEXT_MAX];
	char static_netmask[OTAFLEET_IPV4_TEXT_MAX];
	char static_gateway[OTAFLEET_IPV4_TEXT_MAX];
	char static_dns[OTAFLEET_IPV4_TEXT_MAX];
	char tenant_id[OTAFLEET_OTA_ID_MAX];
	char executor_id[OTAFLEET_OTA_ID_MAX];
	int32_t tls_ca_tag;
	int32_t tls_identity_tag;
	int32_t relay_ca_tag;
	int32_t artifact_ca_tag;
	bool recovery_enabled;
	uint16_t recovery_port;
	char recovery_allowed_cidr[OTAFLEET_IPV4_CIDR_MAX];
	int32_t recovery_ca_tag;
	int32_t recovery_identity_tag;
	char command_key_name[OTAFLEET_OTA_TOKEN_MAX];
	uint64_t command_key_version;
	uint32_t command_key_psa_id;
};

int otafleet_ota_provisioning_load(struct otafleet_ota_provisioning *provisioning);
bool otafleet_ota_provisioning_is_valid(const struct otafleet_ota_provisioning *provisioning);
int otafleet_ota_credentials_validate(const struct otafleet_ota_provisioning *provisioning);

int otafleet_ota_durable_load(struct otafleet_ota_durable_state *state);
int otafleet_ota_durable_save(struct otafleet_ota_durable_state *state);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_PROVISIONING_H_ */
