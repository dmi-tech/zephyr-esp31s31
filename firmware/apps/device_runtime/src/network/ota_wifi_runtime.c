/* SPDX-License-Identifier: Apache-2.0 */
#include <ota_wifi_config.h>
#include <errno.h>
#include <string.h>
#include <mbedtls/platform_util.h>
#include <psa/internal_trusted_storage.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

LOG_MODULE_REGISTER(otafleet_wifi_config, LOG_LEVEL_INF);
K_MUTEX_DEFINE(wifi_config_lock);
static struct otafleet_wifi_config_record current;
/* UID4 remains the schema-1 confirmed fallback for previous firmware. UID5
 * atomically owns the trial plus its remote transaction binding. */
struct wifi_transaction_record {
	struct otafleet_wifi_config_record config;
	char transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE];
};
static char current_transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE];
static bool ready;
static int64_t staged_at;
static int64_t trial_deadline;

BUILD_ASSERT(sizeof(struct wifi_transaction_record) <= CONFIG_SECURE_STORAGE_ITS_MAX_DATA_SIZE);

static bool transaction_id_valid(const char *id)
{
	if (id == NULL) {
		return false;
	}
	if (id[0] == '\0') {
		return true;
	}
	size_t id_length = 0U;
	while (id_length < OTAFLEET_WIFI_TRANSACTION_ID_SIZE && id[id_length] != '\0') {
		++id_length;
	}
	if (id_length != 36U) {
		return false;
	}
	for (size_t i = 0U; i < 36U; ++i) {
		if (i == 8U || i == 13U || i == 18U || i == 23U) {
			if (id[i] != '-') {
				return false;
			}
		} else if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) {
			return false;
		}
	}
	return id[14] >= '1' && id[14] <= '5' && strchr("89ab", id[19]) != NULL;
}

static int save(const struct otafleet_wifi_config_record *record, const char *id)
{
	struct wifi_transaction_record durable = {.config = *record};
	memcpy(durable.transaction_id, id, strlen(id) + 1U);
	int result = psa_its_set(OTAFLEET_WIFI_TRANSACTION_UID, sizeof(durable), &durable,
				 PSA_STORAGE_FLAG_NONE) == PSA_SUCCESS
			     ? 0
			     : -EIO;
	mbedtls_platform_zeroize(&durable, sizeof(durable));
	return result;
}

static int mirror_confirmed(const struct otafleet_wifi_config_record *record)
{
	struct otafleet_wifi_config_record fallback = *record;
	fallback.phase = OTAFLEET_WIFI_STABLE;
	memset(&fallback.candidate, 0, sizeof(fallback.candidate));
	int result = psa_its_set(OTAFLEET_WIFI_CONFIG_UID, sizeof(fallback), &fallback,
				 PSA_STORAGE_FLAG_NONE) == PSA_SUCCESS
			     ? 0
			     : -EIO;
	mbedtls_platform_zeroize(&fallback, sizeof(fallback));
	return result;
}

static void trial_expired(struct k_work *work)
{
	(void)work;
	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	if (ready && current.phase == OTAFLEET_WIFI_TRYING) {
		/* TRYING is already durable. Next boot reverts even if power dies now. */
		LOG_WRN("Wi-Fi trial expired; restoring the previous configuration");
		sys_reboot(SYS_REBOOT_COLD);
	}
	k_mutex_unlock(&wifi_config_lock);
}
K_WORK_DELAYABLE_DEFINE(trial_timer, trial_expired);

int otafleet_wifi_runtime_init(struct otafleet_ota_provisioning *p, bool allow_trial)
{
	struct otafleet_wifi_config_record record = {0};
	struct wifi_transaction_record durable = {0};
	struct psa_storage_info_t info;
	size_t length = 0U;
	int result = 0;
	psa_status_t status;

	if (strcmp(p->network_link, "wifi") != 0) {
		return -EPROTOTYPE;
	}
	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	memset(current_transaction_id, 0, sizeof(current_transaction_id));
	status = psa_its_get_info(OTAFLEET_WIFI_CONFIG_UID, &info);
	if (status == PSA_ERROR_DOES_NOT_EXIST) {
		record.magic = OTAFLEET_WIFI_CONFIG_MAGIC;
		record.schema = OTAFLEET_WIFI_CONFIG_SCHEMA;
		memcpy(record.active.ssid, p->wifi_ssid, sizeof(record.active.ssid));
		memcpy(record.active.psk, p->wifi_psk, sizeof(record.active.psk));
		record.active.psk_length = p->wifi_psk_length;
		memcpy(record.active.dns, p->dns_override, sizeof(record.active.dns));
		memcpy(record.active.dns_fallback, p->dns_fallback,
		       sizeof(record.active.dns_fallback));
	} else if (status != PSA_SUCCESS || info.size != sizeof(record) ||
		   psa_its_get(OTAFLEET_WIFI_CONFIG_UID, 0, sizeof(record), &record, &length) !=
			   PSA_SUCCESS ||
		   length != sizeof(record)) {
		result = -EIO;
	}
	if (result == 0 && !otafleet_wifi_config_valid(&record)) {
		result = -EINVAL;
	}
	if (result == 0) {
		status = psa_its_get_info(OTAFLEET_WIFI_TRANSACTION_UID, &info);
		if (status == PSA_SUCCESS) {
			if (info.size != sizeof(durable) ||
			    psa_its_get(OTAFLEET_WIFI_TRANSACTION_UID, 0, sizeof(durable), &durable,
					&length) != PSA_SUCCESS ||
			    length != sizeof(durable) ||
			    !otafleet_wifi_config_valid(&durable.config) ||
			    !transaction_id_valid(durable.transaction_id)) {
				result = -EINVAL;
			} else if (durable.config.revision >= record.revision) {
				record = durable.config;
				memcpy(current_transaction_id, durable.transaction_id,
				       sizeof(current_transaction_id));
			}
			/* A newer UID4 revision came from an older/local recovery firmware.
			 * Adopt it without attributing its change to a remote transaction. */
		} else if (status != PSA_ERROR_DOES_NOT_EXIST) {
			result = -EIO;
		}
	}
	if (result == 0) {
		otafleet_wifi_config_boot(&record, allow_trial);
		result = save(&record, current_transaction_id);
		if (result == 0) {
			result = mirror_confirmed(&record);
		}
	}
	if (result == 0) {
		const struct otafleet_wifi_profile *profile =
			record.phase == OTAFLEET_WIFI_TRYING ? &record.candidate : &record.active;

		current = record;
		memcpy(p->wifi_ssid, profile->ssid, sizeof(p->wifi_ssid));
		memcpy(p->wifi_psk, profile->psk, sizeof(p->wifi_psk));
		p->wifi_psk_length = profile->psk_length;
		memcpy(p->dns_override, profile->dns, sizeof(p->dns_override));
		memcpy(p->dns_fallback, profile->dns_fallback, sizeof(p->dns_fallback));
		ready = true;
		if (current.phase == OTAFLEET_WIFI_TRYING) {
			/* Kconfig limits the trial to 600 seconds. */
			const int64_t trial_budget_ms =
				INT64_C(1000) * CONFIG_OTAFLEET_WIFI_CONFIG_TRIAL_SECONDS;
			int64_t started_ms = k_uptime_get();
			trial_deadline = started_ms > INT64_MAX - trial_budget_ms
						 ? INT64_MAX
						 : started_ms + trial_budget_ms;
			k_work_reschedule(&trial_timer,
					  K_SECONDS(CONFIG_OTAFLEET_WIFI_CONFIG_TRIAL_SECONDS));
		}
	}
	mbedtls_platform_zeroize(&record, sizeof(record));
	mbedtls_platform_zeroize(&durable, sizeof(durable));
	k_mutex_unlock(&wifi_config_lock);
	return result;
}

int otafleet_wifi_runtime_stage(const struct otafleet_wifi_profile *profile, uint32_t revision)
{
	return otafleet_wifi_runtime_stage_transaction(profile, revision, "");
}

int otafleet_wifi_runtime_stage_transaction(const struct otafleet_wifi_profile *profile,
					    uint32_t revision, const char *transaction_id)
{
	int result;
	struct otafleet_wifi_config_record next;
	if (!transaction_id_valid(transaction_id)) {
		return -EINVAL;
	}

	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	if (!ready || !boot_is_img_confirmed()) {
		k_mutex_unlock(&wifi_config_lock);
		return -EBUSY;
	}
	next = current;
	result = otafleet_wifi_config_stage(&next, profile, revision);
	if (result == 0) {
		result = save(&next, transaction_id);
	}
	if (result == 0) {
		current = next;
		memset(current_transaction_id, 0, sizeof(current_transaction_id));
		memcpy(current_transaction_id, transaction_id, strlen(transaction_id) + 1U);
		staged_at = k_uptime_get();
	}
	mbedtls_platform_zeroize(&next, sizeof(next));
	k_mutex_unlock(&wifi_config_lock);
	return result;
}

void otafleet_wifi_runtime_service(bool allow_reboot)
{
	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	/* Also enforce from the main control path if the system workqueue is busy. */
	if (ready && current.phase == OTAFLEET_WIFI_TRYING && k_uptime_get() >= trial_deadline) {
		sys_reboot(SYS_REBOOT_COLD);
	}
	if (ready && allow_reboot && boot_is_img_confirmed() &&
	    current.phase == OTAFLEET_WIFI_STAGED && k_uptime_get() - staged_at >= 2000) {
		LOG_INF("Applying staged Wi-Fi configuration; firmware and identity are unchanged");
		sys_reboot(SYS_REBOOT_COLD);
	}
	k_mutex_unlock(&wifi_config_lock);
}

bool otafleet_wifi_runtime_pending(void)
{
	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	bool pending = ready && (current.phase == OTAFLEET_WIFI_STAGED ||
				 current.phase == OTAFLEET_WIFI_TRYING);
	k_mutex_unlock(&wifi_config_lock);
	return pending;
}

int otafleet_wifi_runtime_verified(void)
{
	int result = 0;
	struct otafleet_wifi_config_record next;

	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	if (ready && current.phase == OTAFLEET_WIFI_TRYING) {
		if (k_uptime_get() >= trial_deadline) {
			k_mutex_unlock(&wifi_config_lock);
			return -ETIMEDOUT;
		}
		next = current;
		result = otafleet_wifi_config_confirm(&next);
		/* Mirror only the health-verified network for old schema-1 firmware.
		 * If power fails between writes, UID5 still reverts conservatively;
		 * UID4 contains a network which has already passed authenticated health. */
		if (result == 0) {
			result = mirror_confirmed(&next);
		}
		if (result == 0) {
			result = save(&next, current_transaction_id);
		}
		if (result == 0) {
			current = next;
			(void)k_work_cancel_delayable(&trial_timer);
			LOG_INF("Wi-Fi configuration committed after authenticated control-plane "
				"verification");
		}
		mbedtls_platform_zeroize(&next, sizeof(next));
	}
	k_mutex_unlock(&wifi_config_lock);
	return result;
}

int otafleet_wifi_runtime_status(uint32_t *revision, uint32_t *phase,
				 struct otafleet_wifi_profile *active)
{
	char id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE];
	return otafleet_wifi_runtime_transaction_status(revision, phase, active, id);
}

int otafleet_wifi_runtime_transaction_status(uint32_t *revision, uint32_t *phase,
					     struct otafleet_wifi_profile *active,
					     char transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE])
{
	k_mutex_lock(&wifi_config_lock, K_FOREVER);
	if (!ready) {
		k_mutex_unlock(&wifi_config_lock);
		return -EAGAIN;
	}
	*revision = current.revision;
	*phase = current.phase;
	*active = current.active;
	memcpy(transaction_id, current_transaction_id, sizeof(current_transaction_id));
	/* Status must never return the PSK, including through a future caller. */
	memset(active->psk, 0, sizeof(active->psk));
	active->psk_length = 0U;
	k_mutex_unlock(&wifi_config_lock);
	return 0;
}
