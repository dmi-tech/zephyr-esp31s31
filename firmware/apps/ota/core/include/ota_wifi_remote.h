/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_OTA_WIFI_REMOTE_H_
#define OTAFLEET_ESP32S3_OTA_WIFI_REMOTE_H_
#include <ota_provisioning.h>
/* Numeric, read-only evidence. Never include network names or secret bytes. */
enum otafleet_wifi_sync_stage {
	OTAFLEET_WIFI_SYNC_IDLE,
	OTAFLEET_WIFI_SYNC_STATUS,
	OTAFLEET_WIFI_SYNC_ENCODE,
	OTAFLEET_WIFI_SYNC_CONNECT,
	OTAFLEET_WIFI_SYNC_HTTP,
	OTAFLEET_WIFI_SYNC_APPLY,
	OTAFLEET_WIFI_SYNC_COMPLETE,
};
struct otafleet_wifi_sync_diagnostics {
	uint32_t stage;
	int32_t result;
	uint32_t http_status;
	uint32_t elapsed_ms;
	uint32_t attempts;
	uint32_t successes;
};
#if defined(CONFIG_OTAFLEET_WIFI_REMOTE_CONFIG)
void otafleet_wifi_remote_diagnostics_read(struct otafleet_wifi_sync_diagnostics *output);
void otafleet_wifi_remote_transport_observe(enum otafleet_wifi_sync_stage stage,
					    uint32_t http_status);
int otafleet_wifi_remote_sync(const struct otafleet_ota_provisioning *provisioning);
int otafleet_wifi_transport_sync(const struct otafleet_ota_provisioning *provisioning,
				 const char *body, char *response, size_t capacity, size_t *length);
#else
static inline void
otafleet_wifi_remote_diagnostics_read(struct otafleet_wifi_sync_diagnostics *output)
{
	*output = (struct otafleet_wifi_sync_diagnostics){0};
}
static inline int otafleet_wifi_remote_sync(const struct otafleet_ota_provisioning *p)
{
	(void)p;
	return 0;
}
#endif
#endif
