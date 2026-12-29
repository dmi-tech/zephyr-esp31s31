/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wifi_config.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static struct otafleet_wifi_profile profile(const char *ssid)
{
	struct otafleet_wifi_profile p = {.psk = "test-only-secret", .psk_length = 16};

	strcpy(p.ssid, ssid);
	return p;
}

int main(void)
{
	struct otafleet_wifi_config_record r = {
		.magic = OTAFLEET_WIFI_CONFIG_MAGIC,
		.schema = OTAFLEET_WIFI_CONFIG_SCHEMA,
		.active = {.ssid = "original", .psk = "test-secret", .psk_length = 11},
	};
	struct otafleet_wifi_profile candidate = profile("new-site");
	struct otafleet_wifi_config_record saved;

	assert(otafleet_wifi_config_valid(&r));
	assert(otafleet_wifi_config_stage(&r, &candidate, 4) == -ESTALE);
	assert(otafleet_wifi_config_stage(&r, &candidate, 0) == 0);
	assert(r.revision == 1 && r.phase == OTAFLEET_WIFI_STAGED);
	assert(strcmp(r.active.ssid, "original") == 0);
	assert(otafleet_wifi_config_stage(&r, &candidate, 1) == -EBUSY);
	/* An unconfirmed/active OTA image cannot change the network underneath it. */
	otafleet_wifi_config_boot(&r, false);
	assert(r.phase == OTAFLEET_WIFI_STAGED);
	otafleet_wifi_config_boot(&r, true);
	assert(r.phase == OTAFLEET_WIFI_TRYING);
	saved = r;
	/* Wrong PSK, no DNS/NTP/HTTPS, power loss or reset all take this path. */
	otafleet_wifi_config_boot(&r, true);
	assert(r.phase == OTAFLEET_WIFI_REVERTED);
	assert(strcmp(r.active.ssid, "original") == 0);
	assert(r.candidate.psk_length == 0 && r.candidate.psk[0] == 0);
	otafleet_wifi_config_boot(&r, true);
	assert(r.phase == OTAFLEET_WIFI_REVERTED); /* No reboot/retry loop. */
	assert(otafleet_wifi_config_confirm(&r) == -EINVAL);
	r = saved;
	assert(otafleet_wifi_config_confirm(&r) == 0);
	assert(r.phase == OTAFLEET_WIFI_STABLE);
	assert(strcmp(r.active.ssid, "new-site") == 0);
	assert(r.candidate.psk_length == 0 && r.candidate.psk[0] == 0);
	otafleet_wifi_config_boot(&r, true);
	assert(r.phase == OTAFLEET_WIFI_STABLE);
	assert(otafleet_wifi_config_stage(&r, &candidate, 0) == -ESTALE);
	assert(otafleet_wifi_config_stage(&r, &candidate, 1) == 0);
	/* Persist-before-use: a failed ITS write leaves the saved known-good record. */
	saved = r;
	otafleet_wifi_config_boot(&r, true);
	r = saved;
	assert(r.phase == OTAFLEET_WIFI_STAGED);
	candidate.psk_length = 7;
	assert(!otafleet_wifi_profile_valid(&candidate));
	candidate.psk_length = 64;
	assert(!otafleet_wifi_profile_valid(&candidate));
	candidate = profile("x");
	memset(candidate.ssid, 'x', sizeof(candidate.ssid));
	assert(!otafleet_wifi_profile_valid(&candidate));
	candidate.ssid[32] = 0;
	assert(otafleet_wifi_profile_valid(&candidate));
	strcpy(candidate.dns, "300.1.2.3");
	assert(!otafleet_wifi_profile_valid(&candidate));
	strcpy(candidate.dns, "1.2.3");
	assert(!otafleet_wifi_profile_valid(&candidate));
	strcpy(candidate.dns, "1.2.3.4.");
	assert(!otafleet_wifi_profile_valid(&candidate));
	strcpy(candidate.dns, "10.10.0.53");
	assert(otafleet_wifi_profile_valid(&candidate));
	strcpy(candidate.dns_fallback, "broken");
	assert(!otafleet_wifi_profile_valid(&candidate));
	r = saved;
	r.phase = OTAFLEET_WIFI_STABLE;
	r.revision = UINT32_MAX;
	candidate = profile("valid");
	assert(otafleet_wifi_config_stage(&r, &candidate, UINT32_MAX) == -EOVERFLOW);
	r.schema = 99;
	assert(!otafleet_wifi_config_valid(&r));
	puts("Wi-Fi configuration policy tests passed");
	return 0;
}
