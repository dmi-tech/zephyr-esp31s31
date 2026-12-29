/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WIFI_CONFIG_H_
#define OTAFLEET_ESP32S3_OTA_WIFI_CONFIG_H_

#include <ota_provisioning.h>

#define OTAFLEET_WIFI_CONFIG_UID          UINT64_C(0x0e0a0004)
#define OTAFLEET_WIFI_CONFIG_MAGIC        UINT32_C(0x57434631)
#define OTAFLEET_WIFI_CONFIG_SCHEMA       1U
#define OTAFLEET_WIFI_TRANSACTION_UID     UINT64_C(0x0e0a0005)
#define OTAFLEET_WIFI_TRANSACTION_ID_SIZE 37U

enum otafleet_wifi_config_phase {
	OTAFLEET_WIFI_STABLE,
	OTAFLEET_WIFI_STAGED,
	OTAFLEET_WIFI_TRYING,
	OTAFLEET_WIFI_REVERTED,
};

/* One atomic protected-storage entry: never split the SSID and its secret. */
struct otafleet_wifi_profile {
	char ssid[OTAFLEET_WIFI_SSID_MAX + 1U];
	uint8_t psk[OTAFLEET_WIFI_PSK_MAX];
	uint8_t psk_length;
	char dns[OTAFLEET_IPV4_TEXT_MAX];
	char dns_fallback[OTAFLEET_IPV4_TEXT_MAX];
};

struct otafleet_wifi_config_record {
	uint32_t magic;
	uint32_t schema;
	uint32_t revision;
	uint32_t phase;
	struct otafleet_wifi_profile active;
	struct otafleet_wifi_profile candidate;
};

bool otafleet_wifi_profile_valid(const struct otafleet_wifi_profile *profile);
bool otafleet_wifi_config_valid(const struct otafleet_wifi_config_record *record);
int otafleet_wifi_config_stage(struct otafleet_wifi_config_record *record,
			       const struct otafleet_wifi_profile *candidate,
			       uint32_t expected_revision);
void otafleet_wifi_config_boot(struct otafleet_wifi_config_record *record, bool allow_trial);
int otafleet_wifi_config_confirm(struct otafleet_wifi_config_record *record);

#if defined(CONFIG_OTAFLEET_WIFI_RUNTIME_CONFIG)
int otafleet_wifi_runtime_init(struct otafleet_ota_provisioning *provisioning, bool allow_trial);
void otafleet_wifi_runtime_service(bool allow_reboot);
int otafleet_wifi_runtime_verified(void);
bool otafleet_wifi_runtime_pending(void);
int otafleet_wifi_runtime_stage(const struct otafleet_wifi_profile *profile, uint32_t revision);
int otafleet_wifi_runtime_status(uint32_t *revision, uint32_t *phase,
				 struct otafleet_wifi_profile *active);
int otafleet_wifi_runtime_stage_transaction(const struct otafleet_wifi_profile *profile,
					    uint32_t revision, const char *transaction_id);
int otafleet_wifi_runtime_transaction_status(
	uint32_t *revision, uint32_t *phase, struct otafleet_wifi_profile *active,
	char transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE]);
#else
static inline int otafleet_wifi_runtime_init(struct otafleet_ota_provisioning *provisioning,
					     bool allow_trial)
{
	(void)provisioning;
	(void)allow_trial;
	return 0;
}
static inline void otafleet_wifi_runtime_service(bool allow_reboot)
{
	(void)allow_reboot;
}
static inline int otafleet_wifi_runtime_verified(void)
{
	return 0;
}
static inline bool otafleet_wifi_runtime_pending(void)
{
	return false;
}
#endif
#endif
