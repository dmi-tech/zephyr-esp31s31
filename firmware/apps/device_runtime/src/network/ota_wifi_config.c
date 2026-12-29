/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wifi_config.h>
#include <errno.h>
#include <string.h>

static bool ipv4_or_empty(const char *text, size_t capacity)
{
	const char *end = memchr(text, '\0', capacity);
	unsigned int value = 0U, digits = 0U, parts = 0U;

	if (end == NULL) {
		return false;
	}
	if (end == text) {
		return true;
	}
	for (const char *p = text; p <= end; ++p) {
		if (*p >= '0' && *p <= '9') {
			value = value * 10U + (unsigned int)(*p - '0');
			if (++digits > 3U || value > 255U) {
				return false;
			}
		} else if (*p == '.' || *p == '\0') {
			if (digits == 0U || ++parts > 4U) {
				return false;
			}
			value = 0U;
			digits = 0U;
		} else {
			return false;
		}
	}
	return parts == 4U;
}

bool otafleet_wifi_profile_valid(const struct otafleet_wifi_profile *p)
{
	return p != NULL && p->ssid[0] != '\0' && memchr(p->ssid, '\0', sizeof(p->ssid)) != NULL &&
	       p->psk_length >= 8U && p->psk_length <= sizeof(p->psk) &&
	       (p->dns[0] != '\0' || p->dns_fallback[0] == '\0') &&
	       ipv4_or_empty(p->dns, sizeof(p->dns)) &&
	       ipv4_or_empty(p->dns_fallback, sizeof(p->dns_fallback));
}

bool otafleet_wifi_config_valid(const struct otafleet_wifi_config_record *r)
{
	return r != NULL && r->magic == OTAFLEET_WIFI_CONFIG_MAGIC &&
	       r->schema == OTAFLEET_WIFI_CONFIG_SCHEMA && r->phase <= OTAFLEET_WIFI_REVERTED &&
	       otafleet_wifi_profile_valid(&r->active) &&
	       ((r->phase != OTAFLEET_WIFI_STAGED && r->phase != OTAFLEET_WIFI_TRYING) ||
		otafleet_wifi_profile_valid(&r->candidate));
}

int otafleet_wifi_config_stage(struct otafleet_wifi_config_record *r,
			       const struct otafleet_wifi_profile *candidate,
			       uint32_t expected_revision)
{
	if (!otafleet_wifi_config_valid(r) || !otafleet_wifi_profile_valid(candidate)) {
		return -EINVAL;
	}
	if (r->revision != expected_revision) {
		return -ESTALE;
	}
	if (r->revision == UINT32_MAX) {
		return -EOVERFLOW;
	}
	if (r->phase == OTAFLEET_WIFI_STAGED || r->phase == OTAFLEET_WIFI_TRYING) {
		return -EBUSY;
	}
	r->candidate = *candidate;
	r->phase = OTAFLEET_WIFI_STAGED;
	++r->revision;
	return 0;
}

void otafleet_wifi_config_boot(struct otafleet_wifi_config_record *r, bool allow_trial)
{
	if (r->phase == OTAFLEET_WIFI_TRYING) {
		/* Reset/power loss before authenticated acceptance: keep known-good. */
		r->phase = OTAFLEET_WIFI_REVERTED;
		memset(&r->candidate, 0, sizeof(r->candidate));
	} else if (r->phase == OTAFLEET_WIFI_STAGED && allow_trial) {
		r->phase = OTAFLEET_WIFI_TRYING;
	}
}

int otafleet_wifi_config_confirm(struct otafleet_wifi_config_record *r)
{
	if (!otafleet_wifi_config_valid(r) || r->phase != OTAFLEET_WIFI_TRYING) {
		return -EINVAL;
	}
	r->active = r->candidate;
	memset(&r->candidate, 0, sizeof(r->candidate));
	r->phase = OTAFLEET_WIFI_STABLE;
	return 0;
}
