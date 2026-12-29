/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <psa/crypto.h>
#include <psa/internal_trusted_storage.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <otafleet_provisioning_bundle.h>
#include <ota_durable_state.h>
#include <ota_provisioning.h>
#include <ota_wifi_config.h>
#include <ota_watchdog.h>

LOG_MODULE_REGISTER(otafleet_mcu_provisioner, LOG_LEVEL_INF);

BUILD_ASSERT(IS_ENABLED(CONFIG_PSA_WANT_ALG_ECDSA) && IS_ENABLED(CONFIG_PSA_WANT_ECC_SECP_R1_256) &&
		     IS_ENABLED(CONFIG_PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_IMPORT),
	     "Factory enrollment requires P-256 identity import support");

struct credential_plan {
	sec_tag_t tag;
	enum tls_credential_type type;
	const uint8_t *value;
	size_t length;
	bool exists;
	bool matches;
};

#define OTAFLEET_MAX_PROVISION_CREDENTIALS 7U

struct completion_marker {
	uint32_t magic;
	int32_t status;
	uint64_t nonce;
};

static void service_watchdog(void)
{
	(void)otafleet_ota_watchdog_feed();
}

static void watchdog_sleep(k_timeout_t delay)
{
	service_watchdog();
	k_sleep(delay);
	service_watchdog();
}

static int reset_completion_marker(void)
{
	const struct flash_area *area;
	int result;

	service_watchdog();
	result = flash_area_open(PARTITION_ID(marker_partition), &area);

	if (result != 0) {
		return result;
	}
	result = flash_area_erase(area, 0U, area->fa_size);
	flash_area_close(area);
	service_watchdog();
	return result;
}

static int reset_rollback_partition(uint8_t partition_id)
{
	const struct flash_area *area;
	int result;

	service_watchdog();
	result = flash_area_open(partition_id, &area);
	if (result != 0) {
		return result;
	}
	result = flash_area_flatten(area, 0U, area->fa_size);
	flash_area_close(area);
	service_watchdog();
	return result;
}

static int reset_rollback_journal(void)
{
	int result = reset_rollback_partition(PARTITION_ID(boot_health_a_partition));

	if (result != 0) {
		return result;
	}
	return reset_rollback_partition(PARTITION_ID(boot_health_b_partition));
}

static int write_completion_marker(int status)
{
	const struct completion_marker marker = {
		.magic = OTAFLEET_PROVISION_MARKER_MAGIC,
		.status = status,
		.nonce = OTAFLEET_PROVISION_MARKER_NONCE,
	};
	const struct flash_area *area;
	int result;

	BUILD_ASSERT(sizeof(marker) == 16U);
	service_watchdog();
	result = flash_area_open(PARTITION_ID(marker_partition), &area);
	if (result != 0) {
		return result;
	}
	result = flash_area_write(area, 0U, &marker, sizeof(marker));
	flash_area_close(area);
	service_watchdog();
	return result;
}

static int inspect_credential(struct credential_plan *plan)
{
	uint8_t *observed;
	size_t length = 0U;
	int result;

	plan->exists = false;
	plan->matches = false;
	service_watchdog();
	result = tls_credential_get(plan->tag, plan->type, NULL, &length);
	if (result == -ENOENT) {
		return 0;
	}
	if (result != -EFBIG) {
		return result != 0 ? result : -EPROTO;
	}
	plan->exists = true;
	observed = k_malloc(length);
	if (observed == NULL) {
		return -ENOMEM;
	}
	result = tls_credential_get(plan->tag, plan->type, observed, &length);
	if (result == 0) {
		plan->matches =
			length == plan->length && memcmp(observed, plan->value, length) == 0;
	}
	memset(observed, 0, length);
	k_free(observed);
	service_watchdog();
	return result;
}

static int provision_credentials(struct credential_plan *plans, size_t count)
{
	uint8_t *previous[OTAFLEET_MAX_PROVISION_CREDENTIALS] = {0};
	size_t previous_lengths[OTAFLEET_MAX_PROVISION_CREDENTIALS] = {0};
	bool restore_failed = false;
	int result = 0;

	if (count > ARRAY_SIZE(previous)) {
		return -E2BIG;
	}

	/* A physical factory enrollment may rotate a CA or device certificate
	 * without erasing unrelated protected state. Keep every replaced value in
	 * RAM until the whole set is installed, and restore the prior set if any
	 * protected-storage operation fails.
	 */
	for (size_t index = 0U; index < count; ++index) {
		if (!plans[index].exists || plans[index].matches) {
			continue;
		}
		result = tls_credential_get(plans[index].tag, plans[index].type, NULL,
					    &previous_lengths[index]);
		if (result != -EFBIG || previous_lengths[index] == 0U) {
			result = result != 0 ? result : -EPROTO;
			goto cleanup;
		}
		previous[index] = k_malloc(previous_lengths[index]);
		if (previous[index] == NULL) {
			result = -ENOMEM;
			goto cleanup;
		}
		result = tls_credential_get(plans[index].tag, plans[index].type, previous[index],
					    &previous_lengths[index]);
		if (result != 0) {
			goto cleanup;
		}
	}

	for (size_t index = 0U; index < count; ++index) {
		if (!plans[index].exists || plans[index].matches) {
			continue;
		}
		result = tls_credential_delete(plans[index].tag, plans[index].type);
		if (result != 0) {
			goto restore;
		}
	}
	for (size_t index = 0U; index < count; ++index) {
		if (plans[index].matches) {
			continue;
		}
		result = tls_credential_add(plans[index].tag, plans[index].type, plans[index].value,
					    plans[index].length);
		if (result != 0) {
			goto restore;
		}
	}
	result = 0;
	goto cleanup;

restore:
	for (size_t index = 0U; index < count; ++index) {
		int delete_result;

		if (plans[index].matches) {
			continue;
		}
		delete_result = tls_credential_delete(plans[index].tag, plans[index].type);
		if (delete_result != 0 && delete_result != -ENOENT) {
			restore_failed = true;
		}
	}
	for (size_t index = 0U; index < count; ++index) {
		if (previous[index] == NULL) {
			continue;
		}
		if (tls_credential_add(plans[index].tag, plans[index].type, previous[index],
				       previous_lengths[index]) != 0) {
			restore_failed = true;
		}
	}
	if (restore_failed) {
		result = -EIO;
	}

cleanup:
	for (size_t index = 0U; index < count; ++index) {
		if (previous[index] != NULL) {
			memset(previous[index], 0, previous_lengths[index]);
			k_free(previous[index]);
		}
	}
	service_watchdog();
	return result;
}

static int inspect_command_key(bool *exists, bool *matches)
{
	psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
	uint8_t observed[sizeof(otafleet_command_public_key)];
	size_t length = 0U;
	psa_status_t status;

	*exists = false;
	*matches = false;
	status = psa_get_key_attributes(OTAFLEET_COMMAND_KEY_PSA_ID, &attributes);
	if (status == PSA_ERROR_INVALID_HANDLE || status == PSA_ERROR_DOES_NOT_EXIST) {
		return 0;
	}
	if (status != PSA_SUCCESS || psa_get_key_type(&attributes) != PSA_KEY_TYPE_RAW_DATA ||
	    psa_get_key_bits(&attributes) != 256U ||
	    psa_get_key_lifetime(&attributes) != PSA_KEY_LIFETIME_PERSISTENT ||
	    psa_get_key_algorithm(&attributes) != PSA_ALG_NONE ||
	    (psa_get_key_usage_flags(&attributes) & PSA_KEY_USAGE_EXPORT) == 0U) {
		psa_reset_key_attributes(&attributes);
		return -EEXIST;
	}
	psa_reset_key_attributes(&attributes);
	status = psa_export_key(OTAFLEET_COMMAND_KEY_PSA_ID, observed, sizeof(observed), &length);
	if (status != PSA_SUCCESS || length != sizeof(otafleet_command_public_key)) {
		memset(observed, 0, sizeof(observed));
		return -EIO;
	}
	*matches = memcmp(observed, otafleet_command_public_key, length) == 0;
	memset(observed, 0, sizeof(observed));
	*exists = true;
	return 0;
}

static psa_status_t import_command_key(const uint8_t *key, size_t length, psa_key_id_t *key_id)
{
	psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
	psa_status_t status;

	psa_set_key_id(&attributes, OTAFLEET_COMMAND_KEY_PSA_ID);
	psa_set_key_lifetime(&attributes, PSA_KEY_LIFETIME_PERSISTENT);
	psa_set_key_type(&attributes, PSA_KEY_TYPE_RAW_DATA);
	psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_EXPORT);
	psa_set_key_algorithm(&attributes, PSA_ALG_NONE);
	status = psa_import_key(&attributes, key, length, key_id);
	psa_reset_key_attributes(&attributes);
	return status;
}

static int provision_command_key(bool exists, bool matches)
{
	uint8_t previous_key[sizeof(otafleet_command_public_key)] = {0};
	size_t previous_length = 0U;
	psa_key_id_t key_id = 0;
	psa_key_id_t restored_key_id = 0;
	psa_status_t status;

	if (matches) {
		return 0;
	}
	if (!exists) {
		status = import_command_key(otafleet_command_public_key,
					    sizeof(otafleet_command_public_key), &key_id);
		return status == PSA_SUCCESS && key_id == OTAFLEET_COMMAND_KEY_PSA_ID ? 0 : -EIO;
	}

	/* Physical factory enrollment is the authority boundary for a signing-key
	 * rotation. Preserve the exportable old public key so a failed import can
	 * restore the previous command path before the tool reports failure.
	 */
	status = psa_export_key(OTAFLEET_COMMAND_KEY_PSA_ID, previous_key, sizeof(previous_key),
				&previous_length);
	if (status != PSA_SUCCESS || previous_length != sizeof(previous_key)) {
		memset(previous_key, 0, sizeof(previous_key));
		return -EIO;
	}
	status = psa_destroy_key(OTAFLEET_COMMAND_KEY_PSA_ID);
	if (status != PSA_SUCCESS) {
		memset(previous_key, 0, sizeof(previous_key));
		return -EIO;
	}
	status = import_command_key(otafleet_command_public_key,
				    sizeof(otafleet_command_public_key), &key_id);
	if (status == PSA_SUCCESS && key_id == OTAFLEET_COMMAND_KEY_PSA_ID) {
		memset(previous_key, 0, sizeof(previous_key));
		return 0;
	}
	if (status == PSA_SUCCESS) {
		(void)psa_destroy_key(key_id);
	}
	(void)import_command_key(previous_key, previous_length, &restored_key_id);
	memset(previous_key, 0, sizeof(previous_key));
	return -EIO;
}

static int provision_tls_identity_key(void)
{
	psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t imported_key = 0;
	psa_key_id_t key_reference = OTAFLEET_TLS_KEY_PSA_ID;
	psa_status_t status;
	int result = -EIO;

	psa_set_key_type(&attributes, OTAFLEET_TLS_KEY_PSA_TYPE);
	psa_set_key_bits(&attributes, OTAFLEET_TLS_KEY_PSA_BITS);
	psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_HASH);
	psa_set_key_algorithm(&attributes, OTAFLEET_TLS_KEY_PSA_ALGORITHM);
	psa_set_key_lifetime(&attributes, PSA_KEY_LIFETIME_PERSISTENT);
	psa_set_key_id(&attributes, OTAFLEET_TLS_KEY_PSA_ID);

	status = psa_destroy_key(OTAFLEET_TLS_KEY_PSA_ID);
	if (status != PSA_SUCCESS && status != PSA_ERROR_INVALID_HANDLE &&
	    status != PSA_ERROR_DOES_NOT_EXIST) {
		goto cleanup;
	}
	status = psa_import_key(&attributes, otafleet_client_private_key_material,
				sizeof(otafleet_client_private_key_material), &imported_key);
	if (status != PSA_SUCCESS || imported_key != OTAFLEET_TLS_KEY_PSA_ID) {
		LOG_ERR("TLS identity key import failed: %d", (int)status);
		goto cleanup;
	}

	result = tls_credential_delete(OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PRIVATE_KEY_PSA);
	if (result != 0 && result != -ENOENT) {
		goto destroy_imported;
	}
	result = tls_credential_delete(OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PRIVATE_KEY);
	if (result != 0 && result != -ENOENT) {
		goto destroy_imported;
	}
	result = tls_credential_add(OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PRIVATE_KEY_PSA,
				    &key_reference, sizeof(key_reference));
	if (result == 0) {
		goto cleanup;
	}

destroy_imported:
	(void)psa_destroy_key(OTAFLEET_TLS_KEY_PSA_ID);
cleanup:
	psa_reset_key_attributes(&attributes);
	return result;
}

static int save_text(const char *name, const char *value)
{
	int result;

	service_watchdog();
	result = settings_save_one(name, value, strlen(value));
	service_watchdog();
	return result;
}

static int save_number(const char *name, uint64_t value)
{
	char text[24];
	int length = snprintf(text, sizeof(text), "%llu", (unsigned long long)value);
	int result;

	if (length < 1 || length >= (int)sizeof(text)) {
		return -ERANGE;
	}
	service_watchdog();
	result = settings_save_one(name, text, (size_t)length);
	service_watchdog();
	return result;
}

static int save_provisioning_settings(void)
{
	int result;

#define SAVE_TEXT(KEY, VALUE)                                                                      \
	do {                                                                                       \
		result = save_text("otafleet/provision/" KEY, VALUE);                              \
		if (result != 0) {                                                                 \
			return result;                                                             \
		}                                                                                  \
	} while (false)
#define SAVE_NUMBER(KEY, VALUE)                                                                    \
	do {                                                                                       \
		result = save_number("otafleet/provision/" KEY, VALUE);                            \
		if (result != 0) {                                                                 \
			return result;                                                             \
		}                                                                                  \
	} while (false)

	SAVE_TEXT("control_host", OTAFLEET_CONTROL_HOST);
	SAVE_TEXT("control_port", OTAFLEET_CONTROL_PORT);
	SAVE_TEXT("control_relay_host", OTAFLEET_CONTROL_RELAY_HOST);
	SAVE_TEXT("artifact_host", OTAFLEET_ARTIFACT_HOST);
	SAVE_TEXT("time_host", OTAFLEET_TIME_HOST);
	SAVE_TEXT("network_link", OTAFLEET_NETWORK_LINK);
	SAVE_TEXT("network_mode", OTAFLEET_NETWORK_MODE);
	SAVE_TEXT("wifi_ssid", OTAFLEET_WIFI_SSID);
	SAVE_TEXT("dns_override", OTAFLEET_DNS_OVERRIDE);
	SAVE_TEXT("dns_fallback", OTAFLEET_DNS_FALLBACK);
	SAVE_TEXT("static_ipv4", OTAFLEET_STATIC_IPV4);
	SAVE_TEXT("static_netmask", OTAFLEET_STATIC_NETMASK);
	SAVE_TEXT("static_gateway", OTAFLEET_STATIC_GATEWAY);
	SAVE_TEXT("static_dns", OTAFLEET_STATIC_DNS);
	SAVE_TEXT("tenant_id", OTAFLEET_TENANT_ID);
	SAVE_TEXT("executor_id", OTAFLEET_EXECUTOR_ID);
	SAVE_TEXT("command_key_name", OTAFLEET_COMMAND_KEY_NAME);
	SAVE_NUMBER("command_key_version", OTAFLEET_COMMAND_KEY_VERSION);
	SAVE_NUMBER("tls_ca_tag", OTAFLEET_TLS_CA_TAG);
	SAVE_NUMBER("tls_identity_tag", OTAFLEET_TLS_IDENTITY_TAG);
	SAVE_NUMBER("relay_ca_tag", OTAFLEET_RELAY_CA_TAG);
	SAVE_NUMBER("artifact_ca_tag", OTAFLEET_ARTIFACT_CA_TAG);
	SAVE_NUMBER("recovery_enabled", OTAFLEET_RECOVERY_ENABLED);
	SAVE_NUMBER("recovery_port", OTAFLEET_RECOVERY_PORT);
	SAVE_TEXT("recovery_allowed_cidr", OTAFLEET_RECOVERY_ALLOWED_CIDR);
	SAVE_NUMBER("recovery_ca_tag", OTAFLEET_RECOVERY_CA_TAG);
	SAVE_NUMBER("recovery_identity_tag", OTAFLEET_RECOVERY_IDENTITY_TAG);
	SAVE_NUMBER("command_key_psa_id", OTAFLEET_COMMAND_KEY_PSA_ID);

#undef SAVE_TEXT
#undef SAVE_NUMBER
	return 0;
}

static int save_wifi_credential(void)
{
#if OTAFLEET_WIFI_PSK_LENGTH > 0
	const struct otafleet_wifi_credential_record record = {
		.magic = OTAFLEET_WIFI_CREDENTIAL_MAGIC,
		.schema = OTAFLEET_WIFI_CREDENTIAL_SCHEMA,
		.psk_length = OTAFLEET_WIFI_PSK_LENGTH,
		.reserved = 0U,
		.psk = OTAFLEET_WIFI_PSK_BYTES,
	};
	psa_status_t status;

	service_watchdog();
	status = psa_its_set((psa_storage_uid_t)OTAFLEET_WIFI_CREDENTIAL_UID, sizeof(record),
			     &record, PSA_STORAGE_FLAG_NONE);
	service_watchdog();
	if (status != PSA_SUCCESS) {
		return -EIO;
	}
	/* Explicit factory provisioning supersedes runtime network overrides. */
	status = psa_its_remove((psa_storage_uid_t)OTAFLEET_WIFI_CONFIG_UID);
	if (status != PSA_SUCCESS && status != PSA_ERROR_DOES_NOT_EXIST) {
		return -EIO;
	}
	status = psa_its_remove((psa_storage_uid_t)OTAFLEET_WIFI_TRANSACTION_UID);
	return status == PSA_SUCCESS || status == PSA_ERROR_DOES_NOT_EXIST ? 0 : -EIO;
#else
	psa_status_t status;

	service_watchdog();
	status = psa_its_remove((psa_storage_uid_t)OTAFLEET_WIFI_CREDENTIAL_UID);
	service_watchdog();
	return status == PSA_SUCCESS || status == PSA_ERROR_DOES_NOT_EXIST ? 0 : -EIO;
#endif
}

static int initialize_durable_ota_state(void)
{
	struct otafleet_ota_durable_state state;
	psa_status_t status;

	/*
	 * A physical factory enrollment is the authority boundary for a clean
	 * device. Overwrite stale or interrupted lab state before the completion
	 * marker is emitted so the restored production image can safely start its
	 * first DHCP and command-poll cycle.
	 */
	service_watchdog();
	otafleet_ota_state_reset(&state);
#if defined(OTAFLEET_INITIAL_COMMAND_CURSOR)
	/* Physical recovery may resume after server-verified terminal commands.
	 * Keep the server-issued, executor-bound cursor opaque. This avoids
	 * replaying historical work after a storage-layout migration; it does not
	 * confirm firmware or change command signature/replay validation.
	 */
	BUILD_ASSERT(sizeof(OTAFLEET_INITIAL_COMMAND_CURSOR) <= sizeof(state.cursor));
	memcpy(state.cursor, OTAFLEET_INITIAL_COMMAND_CURSOR,
	       sizeof(OTAFLEET_INITIAL_COMMAND_CURSOR));
	otafleet_ota_state_seal(&state);
#endif
	status = psa_its_set((psa_storage_uid_t)OTAFLEET_OTA_STATE_UID, sizeof(state), &state,
			     PSA_STORAGE_FLAG_NONE);
	memset(&state, 0, sizeof(state));
	service_watchdog();
	return status == PSA_SUCCESS ? 0 : -EIO;
}

#if defined(OTAFLEET_IDENTITY_REBIND_ONLY)
struct identity_rebind_read {
	char *value;
	size_t capacity;
	ssize_t length;
};

static int replace_identity_credentials(void)
{
	struct credential_plan credentials[] = {
		{OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
		 otafleet_client_certificate, sizeof(otafleet_client_certificate), false, false},
		{OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PRIVATE_KEY, otafleet_client_private_key,
		 sizeof(otafleet_client_private_key), false, false},
	};
	uint8_t *previous[ARRAY_SIZE(credentials)] = {0};
	size_t previous_lengths[ARRAY_SIZE(credentials)] = {0};
	int result = 0;

	/* Rebinding the executor UUID also requires a certificate whose sole URI
	 * SAN names that executor. Preserve both old identity credentials in RAM
	 * so an API failure while replacing the pair restores the prior identity.
	 */
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		result = tls_credential_get(credentials[index].tag, credentials[index].type, NULL,
					    &previous_lengths[index]);
		if (result != -EFBIG || previous_lengths[index] == 0U) {
			result = result != 0 ? result : -ENOENT;
			goto cleanup;
		}
		previous[index] = k_malloc(previous_lengths[index]);
		if (previous[index] == NULL) {
			result = -ENOMEM;
			goto cleanup;
		}
		result = tls_credential_get(credentials[index].tag, credentials[index].type,
					    previous[index], &previous_lengths[index]);
		if (result != 0) {
			goto cleanup;
		}
	}

	if (previous_lengths[0] == credentials[0].length &&
	    previous_lengths[1] == credentials[1].length &&
	    memcmp(previous[0], credentials[0].value, credentials[0].length) == 0 &&
	    memcmp(previous[1], credentials[1].value, credentials[1].length) == 0) {
		goto cleanup;
	}

	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		result = tls_credential_delete(credentials[index].tag, credentials[index].type);
		if (result != 0) {
			goto restore;
		}
	}
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		result = tls_credential_add(credentials[index].tag, credentials[index].type,
					    credentials[index].value, credentials[index].length);
		if (result != 0) {
			goto restore;
		}
	}
	goto cleanup;

restore:
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		(void)tls_credential_delete(credentials[index].tag, credentials[index].type);
	}
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		if (previous[index] != NULL && previous_lengths[index] != 0U) {
			(void)tls_credential_add(credentials[index].tag, credentials[index].type,
						 previous[index], previous_lengths[index]);
		}
	}
	if (result == 0) {
		result = -EIO;
	}

cleanup:
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		if (previous[index] != NULL) {
			memset(previous[index], 0, previous_lengths[index]);
			k_free(previous[index]);
		}
	}
	service_watchdog();
	return result;
}

static int read_identity_rebind_value(const char *key, size_t len, settings_read_cb read_cb,
				      void *cb_arg, void *param)
{
	struct identity_rebind_read *read = param;

	ARG_UNUSED(key);
	if (len >= read->capacity) {
		return -ENOSPC;
	}
	read->length = read_cb(cb_arg, read->value, len);
	return read->length < 0 ? (int)read->length : 0;
}

int main(void)
{
	char current_executor[OTAFLEET_OTA_ID_MAX] = {0};
	struct identity_rebind_read read = {
		.value = current_executor,
		.capacity = sizeof(current_executor),
		.length = -ENOENT,
	};
	int phase = 10;
	int result;

	result = otafleet_ota_watchdog_start();
	if (result != 0) {
		phase = 1;
		goto failed;
	}
	result = reset_completion_marker();
	if (result != 0 || settings_subsys_init() != 0 || psa_crypto_init() != PSA_SUCCESS) {
		result = -EIO;
		goto failed;
	}
	phase = 20;
	result = settings_load_subtree_direct("otafleet/provision/executor_id",
					      read_identity_rebind_value, &read);
	if (result != 0 || read.length < 0 ||
	    read.length != strlen(OTAFLEET_IDENTITY_REBIND_FROM)) {
		result = result != 0 ? result : read.length < 0 ? (int)read.length : -EINVAL;
		goto failed;
	}
	current_executor[read.length] = '\0';
	if (strcmp(current_executor, OTAFLEET_IDENTITY_REBIND_FROM) != 0 ||
	    strlen(OTAFLEET_IDENTITY_REBIND_TO) != 36U) {
		result = -EPERM;
		goto failed;
	}
	phase = 30;
	result = replace_identity_credentials();
	if (result == 0) {
		phase = 35;
		result = save_text("otafleet/provision/executor_id", OTAFLEET_IDENTITY_REBIND_TO);
	}
	if (result == 0) {
		phase = 40;
		result = initialize_durable_ota_state();
	}
	if (result == 0) {
		phase = 50;
		result = boot_write_img_confirmed();
	}
	if (result == 0) {
		phase = 60;
		result = write_completion_marker(0);
	}
	if (result == 0) {
		memset(current_executor, 0, sizeof(current_executor));
		for (;;) {
			LOG_INF("OTAFLEET_IDENTITY_REBIND_COMPLETE executor=%s nonce=%016llx",
				OTAFLEET_IDENTITY_REBIND_TO,
				(unsigned long long)OTAFLEET_PROVISION_MARKER_NONCE);
			watchdog_sleep(K_SECONDS(2));
		}
	}

failed:
	memset(current_executor, 0, sizeof(current_executor));
	result = -(phase * 1000 + (result < 0 ? -result : result));
	(void)write_completion_marker(result);
	for (;;) {
		LOG_ERR("OTAFLEET_IDENTITY_REBIND_FAILED code=%d nonce=%016llx", result,
			(unsigned long long)OTAFLEET_PROVISION_MARKER_NONCE);
		watchdog_sleep(K_SECONDS(2));
	}
	return 0;
}
#else
int main(void)
{
	struct credential_plan credentials[] = {
		{OTAFLEET_TLS_CA_TAG, TLS_CREDENTIAL_CA_CERTIFICATE, otafleet_server_ca,
		 sizeof(otafleet_server_ca), false, false},
		{OTAFLEET_RELAY_CA_TAG, TLS_CREDENTIAL_CA_CERTIFICATE, otafleet_relay_ca,
		 sizeof(otafleet_relay_ca), false, false},
		{OTAFLEET_ARTIFACT_CA_TAG, TLS_CREDENTIAL_CA_CERTIFICATE, otafleet_artifact_ca,
		 sizeof(otafleet_artifact_ca), false, false},
		{OTAFLEET_TLS_IDENTITY_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
		 otafleet_client_certificate, sizeof(otafleet_client_certificate), false, false},
#if OTAFLEET_RECOVERY_ENABLED
		{OTAFLEET_RECOVERY_CA_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
		 otafleet_recovery_client_ca, sizeof(otafleet_recovery_client_ca), false, false},
		{OTAFLEET_RECOVERY_IDENTITY_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
		 otafleet_recovery_server_certificate, sizeof(otafleet_recovery_server_certificate),
		 false, false},
		{OTAFLEET_RECOVERY_IDENTITY_TAG, TLS_CREDENTIAL_PRIVATE_KEY,
		 otafleet_recovery_server_private_key, sizeof(otafleet_recovery_server_private_key),
		 false, false},
#endif
	};
	bool command_key_exists = false;
	bool command_key_matches = false;
	int phase = 10;
	int result;

	result = otafleet_ota_watchdog_start();
	if (result != 0) {
		phase = 1;
		goto failed;
	}
	result = reset_completion_marker();
	if (result != 0 || settings_subsys_init() != 0 || psa_crypto_init() != PSA_SUCCESS) {
		result = -EIO;
		goto failed;
	}
	for (size_t index = 0U; index < ARRAY_SIZE(credentials); ++index) {
		service_watchdog();
		phase = 20 + (int)index;
		result = inspect_credential(&credentials[index]);
		service_watchdog();
		if (result != 0) {
			goto failed;
		}
	}
	phase = 30;
	service_watchdog();
	result = inspect_command_key(&command_key_exists, &command_key_matches);
	service_watchdog();
	if (result != 0) {
		goto failed;
	}
	phase = 40;
	result = provision_credentials(credentials, ARRAY_SIZE(credentials));
	if (result != 0) {
		goto failed;
	}
	phase = 50;
	service_watchdog();
	result = provision_tls_identity_key();
	service_watchdog();
	if (result == 0) {
		phase = 55;
		result = provision_command_key(command_key_exists, command_key_matches);
	}
	service_watchdog();
	if (result == 0) {
		phase = 60;
		result = save_provisioning_settings();
	}
	if (result == 0) {
		phase = 63;
		result = save_wifi_credential();
	}
	if (result == 0) {
		phase = 65;
		result = initialize_durable_ota_state();
	}
	if (result == 0) {
		phase = 67;
		result = reset_rollback_journal();
	}
	if (result == 0) {
		phase = 70;
		result = boot_write_img_confirmed();
	}
	if (result == 0) {
		phase = 80;
		result = write_completion_marker(0);
	}
	if (result == 0) {
		for (;;) {
			LOG_INF("OTAFLEET_PROVISIONING_COMPLETE executor=%s nonce=%016llx",
				OTAFLEET_EXECUTOR_ID,
				(unsigned long long)OTAFLEET_PROVISION_MARKER_NONCE);
			watchdog_sleep(K_SECONDS(2));
		}
	}

failed:
	result = -(phase * 1000 + (result < 0 ? -result : result));
	(void)write_completion_marker(result);
	for (;;) {
		LOG_ERR("OTAFLEET_PROVISIONING_FAILED code=%d nonce=%016llx", result,
			(unsigned long long)OTAFLEET_PROVISION_MARKER_NONCE);
		watchdog_sleep(K_SECONDS(2));
	}
	return 0;
}
#endif
