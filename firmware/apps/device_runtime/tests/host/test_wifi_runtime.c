/* SPDX-License-Identifier: Apache-2.0 */
#include <wifi_runtime_shim.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* Include the real runtime with only platform IO substituted. */
#include "../../src/network/ota_wifi_runtime.c"

static struct wifi_transaction_record transaction_storage;
#define storage transaction_storage.config
static struct otafleet_wifi_config_record legacy_storage;
static bool legacy_stored;
static bool stored, fail_write, fail_read, confirmed = true;
static int reboot_count;
static int64_t uptime;

int64_t k_uptime_get(void)
{
	return uptime;
}
bool boot_is_img_confirmed(void)
{
	return confirmed;
}
void sys_reboot(int type)
{
	(void)type;
	++reboot_count;
}
psa_status_t psa_its_get_info(uint64_t uid, struct psa_storage_info_t *info)
{
	assert(uid == OTAFLEET_WIFI_CONFIG_UID || uid == OTAFLEET_WIFI_TRANSACTION_UID);
	if (fail_read) {
		return -2;
	}
	if (uid == OTAFLEET_WIFI_CONFIG_UID) {
		if (!legacy_stored) {
			return PSA_ERROR_DOES_NOT_EXIST;
		}
		info->size = sizeof(legacy_storage);
		return PSA_SUCCESS;
	}
	if (!stored) {
		return PSA_ERROR_DOES_NOT_EXIST;
	}
	info->size = sizeof(transaction_storage);
	return PSA_SUCCESS;
}
psa_status_t psa_its_get(uint64_t uid, size_t offset, size_t size, void *data, size_t *length)
{
	assert(offset == 0);
	if (uid == OTAFLEET_WIFI_CONFIG_UID) {
		assert(size == sizeof(legacy_storage));
		memcpy(data, &legacy_storage, size);
	} else {
		assert(uid == OTAFLEET_WIFI_TRANSACTION_UID && size == sizeof(transaction_storage));
		memcpy(data, &transaction_storage, size);
	}
	*length = size;
	return PSA_SUCCESS;
}
psa_status_t psa_its_set(uint64_t uid, size_t size, const void *data, int flags)
{
	assert(flags == PSA_STORAGE_FLAG_NONE);
	if (fail_write) {
		return -2;
	}
	if (uid == OTAFLEET_WIFI_CONFIG_UID) {
		assert(size == sizeof(legacy_storage));
		memcpy(&legacy_storage, data, size);
		legacy_stored = true;
	} else {
		assert(uid == OTAFLEET_WIFI_TRANSACTION_UID && size == sizeof(transaction_storage));
		memcpy(&transaction_storage, data, size);
		stored = true;
	}
	return PSA_SUCCESS;
}

static int simulate_boot(struct otafleet_ota_provisioning *p, bool allow_trial)
{
	ready = false;
	memset(&current, 0, sizeof(current));
	trial_timer.scheduled = false;
	uptime = 0;
	return otafleet_wifi_runtime_init(p, allow_trial);
}

int main(void)
{
	struct otafleet_ota_provisioning factory = {
		.network_link = "wifi",
		.network_mode = "dhcp",
		.wifi_ssid = "factory-network",
		.wifi_psk = "test-only-secret",
		.wifi_psk_length = 16,
	};
	struct otafleet_ota_provisioning running = factory;
	struct otafleet_wifi_profile candidate = {
		.ssid = "new-network",
		.psk = "test-new-secret",
		.psk_length = 15,
	};
	struct otafleet_wifi_profile public_status;
	uint32_t revision, phase;

	assert(simulate_boot(&running, true) == 0);
	assert(stored && storage.phase == OTAFLEET_WIFI_STABLE);
	assert(!trial_timer.scheduled);
	assert(otafleet_wifi_runtime_status(&revision, &phase, &public_status) == 0);
	assert(public_status.psk_length == 0 && public_status.psk[0] == 0);
	confirmed = false;
	assert(otafleet_wifi_runtime_stage(&candidate, 0) == -EBUSY);
	confirmed = true;
	fail_write = true;
	assert(otafleet_wifi_runtime_stage(&candidate, 0) == -EIO);
	assert(current.phase == OTAFLEET_WIFI_STABLE && storage.revision == 0);
	fail_write = false;
	assert(otafleet_wifi_runtime_stage(&candidate, 0) == 0);
	assert(storage.phase == OTAFLEET_WIFI_STAGED);
	assert(otafleet_wifi_runtime_pending());
	uptime = 3000;
	otafleet_wifi_runtime_service(false);
	assert(reboot_count == 0); /* Busy OTA must finish before a Wi-Fi reboot. */
	otafleet_wifi_runtime_service(true);
	assert(reboot_count == 1);
	running = factory;
	assert(simulate_boot(&running, false) == 0);
	assert(strcmp(running.wifi_ssid, "factory-network") == 0);
	assert(storage.phase == OTAFLEET_WIFI_STAGED && !trial_timer.scheduled);
	fail_write = true;
	assert(simulate_boot(&running, true) == -EIO);
	assert(strcmp(running.wifi_ssid, "factory-network") == 0);
	assert(storage.phase == OTAFLEET_WIFI_STAGED); /* Cannot try before durable marker. */
	fail_write = false;
	assert(simulate_boot(&running, true) == 0);
	assert(strcmp(running.wifi_ssid, "new-network") == 0);
	assert(storage.phase == OTAFLEET_WIFI_TRYING && trial_timer.scheduled);
	assert(otafleet_wifi_runtime_stage(&candidate, 1) == -EBUSY);
	fail_write = true;
	assert(otafleet_wifi_runtime_verified() == -EIO);
	assert(storage.phase == OTAFLEET_WIFI_TRYING && trial_timer.scheduled);
	fail_write = false;
	trial_timer.handler(NULL);
	assert(reboot_count == 2);
	running = factory;
	assert(simulate_boot(&running, true) == 0);
	assert(storage.phase == OTAFLEET_WIFI_REVERTED && !trial_timer.scheduled);
	assert(strcmp(running.wifi_ssid, "factory-network") == 0);
	otafleet_wifi_runtime_service(true);
	trial_timer.handler(NULL);
	assert(reboot_count == 2); /* Internet outage is not a reset condition. */
	assert(otafleet_wifi_runtime_stage(&candidate, 1) == 0);
	assert(simulate_boot(&running, true) == 0);
	assert(otafleet_wifi_runtime_verified() == 0);
	assert(storage.phase == OTAFLEET_WIFI_STABLE && !trial_timer.scheduled);
	assert(!otafleet_wifi_runtime_pending());
	trial_timer.handler(NULL); /* Queued timeout cannot undo a committed profile. */
	assert(reboot_count == 2);
	running = factory;
	assert(simulate_boot(&running, true) == 0);
	assert(strcmp(running.wifi_ssid, "new-network") == 0);
	assert(running.wifi_psk_length == 15);
	assert(otafleet_wifi_runtime_stage(&candidate, 2) == 0);
	assert(simulate_boot(&running, true) == 0);
	uptime = trial_deadline;
	assert(otafleet_wifi_runtime_verified() == -ETIMEDOUT);
	assert(storage.phase == OTAFLEET_WIFI_TRYING);
	otafleet_wifi_runtime_service(false);
	assert(reboot_count == 3); /* Monotonic deadline also works without the workqueue. */
	fail_read = true;
	assert(simulate_boot(&running, true) == -EIO);
	assert(!ready);
	fail_read = false;
	storage.schema = 99;
	assert(simulate_boot(&running, true) == -EINVAL);
	assert(!ready);
	storage.schema = OTAFLEET_WIFI_CONFIG_SCHEMA;
	assert(simulate_boot(&running, true) == 0);
	char transaction_id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE];
	const char *remote_id = "77777777-7777-4777-8777-777777777777";
	uint32_t base_revision = storage.revision;
	assert(otafleet_wifi_runtime_stage_transaction(&candidate, base_revision, "bad") ==
	       -EINVAL);
	assert(otafleet_wifi_runtime_stage_transaction(&candidate, base_revision, remote_id) == 0);
	assert(strcmp(transaction_storage.transaction_id, remote_id) == 0);
	assert(legacy_storage.phase == OTAFLEET_WIFI_STABLE);
	assert(simulate_boot(&running, true) == 0);
	assert(otafleet_wifi_runtime_verified() == 0);
	assert(otafleet_wifi_runtime_transaction_status(&revision, &phase, &public_status,
							transaction_id) == 0);
	assert(strcmp(transaction_id, remote_id) == 0 && revision == base_revision + 1U);
	assert(strcmp(legacy_storage.active.ssid, candidate.ssid) == 0);
	assert(legacy_storage.candidate.psk_length == 0U);
	assert(otafleet_wifi_runtime_stage(&candidate, revision) == 0);
	assert(transaction_storage.transaction_id[0] ==
	       '\0'); /* Local writes cannot impersonate a cloud result. */
	puts("Wi-Fi runtime persistence/fault-injection tests passed");
	return 0;
}
