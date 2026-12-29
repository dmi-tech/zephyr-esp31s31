/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ota_recovery.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <psa/crypto.h>
#include <psa/internal_trusted_storage.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/base64.h>

#include <ota_ed25519.h>
#include <ota_status_led.h>
#include <image/ota_image_fingerprint_flash.h>
#include <rollback/ota_rollback_flash.h>
#include <rollback/ota_rollback_runtime.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>

#define RECOVERY_STATE_UID              ((psa_storage_uid_t)UINT64_C(0x0e0a0007))
#define RECOVERY_LEGACY_UID             ((psa_storage_uid_t)OTAFLEET_WIFI_CREDENTIAL_UID)
#define RECOVERY_STATE_MAGIC            UINT32_C(0x52454331)
#define RECOVERY_STATE_SCHEMA           2U
#define RECOVERY_SIGNATURE_CONTEXT      "dmi.otafleet.recovery-command.v1\0"
#define RECOVERY_THREAD_STACK_SIZE      8192U
#define RECOVERY_THREAD_PRIORITY        7
#define RECOVERY_SOCKET_TIMEOUT_SECONDS 5
#define RECOVERY_RATE_WINDOW_MS         INT64_C(60000)
#define RECOVERY_RATE_REQUESTS          6U
#define RECOVERY_TLS_GATE_WAIT          K_SECONDS(5)

LOG_MODULE_REGISTER(otafleet_ota_recovery, LOG_LEVEL_INF);

struct recovery_replay_v1 {
	uint32_t magic;
	uint32_t schema;
	uint32_t crc32;
	uint32_t reserved;
	uint64_t last_sequence;
	char last_request_id[OTAFLEET_RECOVERY_UUID_MAX];
};

/* Atomic ITS replacement binds replay receipt and pending action. The image
 * identities prevent replaying an already-completed rollback in reverse.
 */
struct recovery_replay_state {
	struct recovery_replay_v1 replay;
	uint32_t action;
	uint8_t origin[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint8_t target[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
};

static struct otafleet_ota_provisioning recovery_provisioning;
static struct recovery_replay_state recovery_replay;
static K_MUTEX_DEFINE(recovery_lock);
static K_MUTEX_DEFINE(tls_gate);
static bool recovery_state_ready;
static atomic_t pending_action = ATOMIC_INIT(OTAFLEET_RECOVERY_ACTION_NONE);
static atomic_t current_ota_phase = ATOMIC_INIT(OTAFLEET_OTA_PHASE_IDLE);
static atomic_t current_network_healthy = ATOMIC_INIT(0);
static int64_t rate_window_started_ms;
static uint32_t rate_window_requests;
static struct k_thread recovery_thread;
K_THREAD_STACK_DEFINE(recovery_thread_stack, RECOVERY_THREAD_STACK_SIZE);

static uint32_t state_crc32(const struct recovery_replay_state *state)
{
	struct recovery_replay_state copy;
	const uint8_t *bytes = (const uint8_t *)&copy;
	uint32_t crc = UINT32_C(0xffffffff);

	memcpy(&copy, state, sizeof(copy));
	copy.replay.crc32 = 0U;
	for (size_t index = 0U; index < sizeof(copy); ++index) {
		crc ^= bytes[index];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static int persist_replay_state(void)
{
	recovery_replay.replay.crc32 = state_crc32(&recovery_replay);
	return psa_its_set(RECOVERY_STATE_UID, sizeof(recovery_replay), &recovery_replay,
			   PSA_STORAGE_FLAG_NONE) == PSA_SUCCESS
		       ? 0
		       : -EIO;
}

static uint32_t legacy_crc32(struct recovery_replay_v1 record)
{
	const uint8_t *bytes = (const uint8_t *)&record;
	uint32_t crc = UINT32_C(0xffffffff);

	record.crc32 = 0U;
	for (size_t index = 0U; index < sizeof(record); ++index) {
		crc ^= bytes[index];
		for (unsigned int bit = 0U; bit < 8U; ++bit) {
			crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1U));
		}
	}
	return ~crc;
}

static int load_replay_state(void)
{
	struct psa_storage_info_t info;
	psa_storage_uid_t source_uid = RECOVERY_STATE_UID;
	size_t bytes_read = 0U;
	psa_status_t status;

	memset(&recovery_replay, 0, sizeof(recovery_replay));
	status = psa_its_get_info(RECOVERY_STATE_UID, &info);
	if (status == PSA_ERROR_DOES_NOT_EXIST) {
		/* Older recovery code collided with factory Wi-Fi credentials. Never
		 * overwrite that UID. Migrate a valid recovery receipt, or initialize
		 * a separate receipt when the old UID contains a valid Wi-Fi header.
		 */
		source_uid = RECOVERY_LEGACY_UID;
		status = psa_its_get_info(source_uid, &info);
		if (status == PSA_SUCCESS &&
		    info.size == sizeof(struct otafleet_wifi_credential_record)) {
			struct {
				uint32_t magic;
				uint16_t schema;
				uint8_t psk_length;
				uint8_t reserved;
			} header;

			status = psa_its_get(source_uid, 0U, sizeof(header), &header, &bytes_read);
			if (status != PSA_SUCCESS || bytes_read != sizeof(header) ||
			    header.magic != OTAFLEET_WIFI_CREDENTIAL_MAGIC ||
			    header.schema != OTAFLEET_WIFI_CREDENTIAL_SCHEMA ||
			    header.psk_length < 8U || header.psk_length > OTAFLEET_WIFI_PSK_MAX) {
				return -EBADMSG;
			}
			status = PSA_ERROR_DOES_NOT_EXIST;
		}
		if (status == PSA_ERROR_DOES_NOT_EXIST) {
			recovery_replay.replay.magic = RECOVERY_STATE_MAGIC;
			recovery_replay.replay.schema = RECOVERY_STATE_SCHEMA;
			return persist_replay_state();
		}
	}
	if (status != PSA_SUCCESS || (info.size != sizeof(recovery_replay) &&
				      info.size != sizeof(struct recovery_replay_v1))) {
		return -EBADMSG;
	}
	status = psa_its_get(source_uid, 0U, info.size, &recovery_replay, &bytes_read);
	if (status != PSA_SUCCESS || bytes_read != info.size ||
	    recovery_replay.replay.magic != RECOVERY_STATE_MAGIC ||
	    memchr(recovery_replay.replay.last_request_id, '\0',
		   sizeof(recovery_replay.replay.last_request_id)) == NULL) {
		return -EBADMSG;
	}
	if (info.size == sizeof(struct recovery_replay_v1)) {
		/* Preserve the anti-replay floor during the one-way schema migration. */
		if (recovery_replay.replay.schema != 1U ||
		    recovery_replay.replay.crc32 != legacy_crc32(recovery_replay.replay)) {
			return -EBADMSG;
		}
		recovery_replay.replay.schema = RECOVERY_STATE_SCHEMA;
		return persist_replay_state();
	}
	if (recovery_replay.replay.schema != RECOVERY_STATE_SCHEMA ||
	    recovery_replay.replay.crc32 != state_crc32(&recovery_replay) ||
	    (recovery_replay.action != OTAFLEET_RECOVERY_ACTION_NONE &&
	     recovery_replay.action != OTAFLEET_RECOVERY_ACTION_REBOOT &&
	     recovery_replay.action != OTAFLEET_RECOVERY_ACTION_ROLLBACK)) {
		return -EBADMSG;
	}
	return source_uid == RECOVERY_LEGACY_UID ? persist_replay_state() : 0;
}

static int running_fingerprint(uint8_t fingerprint[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE])
{
	uint8_t area = PARTITION_ID(slot0_partition);

	return otafleet_image_fingerprint_flash(area, boot_get_image_start_offset(area),
						fingerprint);
}

static int reconcile_pending_action(void)
{
	uint8_t running[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	uint32_t action = recovery_replay.action;

	if (action == OTAFLEET_RECOVERY_ACTION_NONE) {
		return 0;
	}
	if (action == OTAFLEET_RECOVERY_ACTION_ROLLBACK) {
		int result = running_fingerprint(running);

		if (result != 0) {
			return result;
		}
		if (memcmp(running, recovery_replay.target, sizeof(running)) != 0) {
			if (memcmp(running, recovery_replay.origin, sizeof(running)) != 0) {
				return -ESTALE;
			}
			atomic_set(&pending_action, (atomic_val_t)action);
			return 0;
		}
	}
	/* A new boot satisfies REBOOT; the exact target satisfies ROLLBACK. */
	recovery_replay.action = OTAFLEET_RECOVERY_ACTION_NONE;
	int result = persist_replay_state();
	if (result != 0) {
		recovery_replay.action = action;
	}
	return result;
}

static int save_replay_state(const struct otafleet_recovery_command *command)
{
	struct recovery_replay_state previous = recovery_replay;
	int result;

	if (command->action == OTAFLEET_RECOVERY_ACTION_ROLLBACK) {
		struct otafleet_rollback_record record;

		result = otafleet_rollback_runtime_validate_manual_recovery();
		if (result == 0) {
			result = otafleet_rollback_flash_load(&record);
		}
		if (result != 0) {
			return result;
		}
		memcpy(recovery_replay.origin, record.primary_fingerprint,
		       sizeof(recovery_replay.origin));
		memcpy(recovery_replay.target, record.recovery_fingerprint,
		       sizeof(recovery_replay.target));
	}
	recovery_replay.replay.last_sequence = command->sequence;
	(void)snprintf(recovery_replay.replay.last_request_id,
		       sizeof(recovery_replay.replay.last_request_id), "%s", command->request_id);
	recovery_replay.action = command->action == OTAFLEET_RECOVERY_ACTION_HEALTH
					 ? OTAFLEET_RECOVERY_ACTION_NONE
					 : (uint32_t)command->action;
	result = persist_replay_state();
	if (result != 0) {
		recovery_replay = previous;
		/* A failed storage call may have committed before returning an error.
		 * Refuse further admissions until startup reads the authoritative copy.
		 */
		recovery_state_ready = false;
	}
	return result;
}

static int64_t realtime_ms(void)
{
	struct timespec now;

	return clock_gettime(CLOCK_REALTIME, &now) == 0
		       ? (int64_t)now.tv_sec * INT64_C(1000) + now.tv_nsec / INT64_C(1000000)
		       : 0;
}

static bool source_allowed(const struct sockaddr_in *peer)
{
	char configured[OTAFLEET_IPV4_CIDR_MAX];
	char *slash;
	char *end = NULL;
	struct in_addr network;
	unsigned long prefix;
	uint32_t mask;
	uint32_t peer_host;
	uint32_t network_host;

	(void)snprintf(configured, sizeof(configured), "%s",
		       recovery_provisioning.recovery_allowed_cidr);
	slash = strchr(configured, '/');
	if (slash == NULL) {
		return false;
	}
	*slash = '\0';
	errno = 0;
	prefix = strtoul(slash + 1, &end, 10);
	if (errno != 0 || end == slash + 1 || *end != '\0' || prefix > 32U ||
	    net_addr_pton(AF_INET, configured, &network) != 0) {
		return false;
	}
	mask = prefix == 0U ? 0U : UINT32_MAX << (32U - prefix);
	peer_host = ntohl(peer->sin_addr.s_addr);
	network_host = ntohl(network.s_addr);
	return (peer_host & mask) == (network_host & mask);
}

static bool rate_limit_allows(void)
{
	const int64_t now = k_uptime_get();

	if (rate_window_started_ms == 0 ||
	    now - rate_window_started_ms >= RECOVERY_RATE_WINDOW_MS) {
		rate_window_started_ms = now;
		rate_window_requests = 0U;
	}
	if (rate_window_requests >= RECOVERY_RATE_REQUESTS) {
		return false;
	}
	++rate_window_requests;
	return true;
}

static bool signature_is_valid(const struct otafleet_recovery_command *command)
{
	const size_t context_length = sizeof(RECOVERY_SIGNATURE_CONTEXT) - 1U;
	uint8_t message[sizeof(RECOVERY_SIGNATURE_CONTEXT) + OTAFLEET_RECOVERY_SIGNED_MAX];
	uint8_t public_key[32];
	uint8_t signature[64];
	uint8_t canonical_signature[OTAFLEET_RECOVERY_SIGNATURE_B64_MAX];
	size_t public_key_length = 0U;
	size_t signature_length = 0U;
	size_t canonical_length = 0U;
	bool valid = false;

	if (command->signed_payload_length > OTAFLEET_RECOVERY_SIGNED_MAX ||
	    base64_decode(signature, sizeof(signature), &signature_length,
			  (const uint8_t *)command->signature_base64,
			  strlen(command->signature_base64)) != 0 ||
	    signature_length != sizeof(signature) ||
	    base64_encode(canonical_signature, sizeof(canonical_signature), &canonical_length,
			  signature, sizeof(signature)) != 0 ||
	    canonical_length != strlen(command->signature_base64) ||
	    memcmp(canonical_signature, command->signature_base64, canonical_length) != 0 ||
	    psa_export_key((psa_key_id_t)recovery_provisioning.command_key_psa_id, public_key,
			   sizeof(public_key), &public_key_length) != PSA_SUCCESS ||
	    public_key_length != sizeof(public_key)) {
		goto out;
	}
	memcpy(message, RECOVERY_SIGNATURE_CONTEXT, context_length);
	memcpy(message + context_length, command->signed_payload, command->signed_payload_length);
	valid = otafleet_ed25519_verify_message(
		message, context_length + command->signed_payload_length, signature, public_key);

out:
	memset(message, 0, sizeof(message));
	memset(public_key, 0, sizeof(public_key));
	memset(signature, 0, sizeof(signature));
	memset(canonical_signature, 0, sizeof(canonical_signature));
	return valid;
}

static int read_command_line(int client, uint8_t *line, size_t capacity, size_t *length)
{
	size_t used = 0U;
	const int64_t deadline = k_uptime_get() + RECOVERY_SOCKET_TIMEOUT_SECONDS * 1000;

	while (used < capacity) {
		int64_t remaining = deadline - k_uptime_get();
		if (remaining <= 0) {
			return -ETIMEDOUT;
		}
		struct timeval timeout = {
			.tv_sec = (long)(remaining / 1000),
			.tv_usec = (long)((remaining % 1000) * 1000),
		};
		if (zsock_setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) <
		    0) {
			return -errno;
		}
		ssize_t received = zsock_recv(client, line + used, capacity - used, 0);
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}

		if (received <= 0) {
			return received == 0 ? -ECONNRESET : -errno;
		}
		used += (size_t)received;
		if (memchr(line, '\n', used) != NULL) {
			const uint8_t *newline = memchr(line, '\n', used);

			*length = (size_t)(newline - line) + 1U;
			return *length == used ? 0 : -EBADMSG;
		}
	}
	return -EMSGSIZE;
}

static void send_response(int client, int code, const char *status, uint64_t sequence)
{
	char response[256];
	int length =
		snprintf(response, sizeof(response),
			 "{\"schema\":\"dmi.otafleet.recovery-response.v1\","
			 "\"code\":%d,\"status\":\"%s\",\"version\":\"%s\","
			 "\"ota_phase\":%ld,\"network_healthy\":%s,"
			 "\"last_sequence\":%llu}\n",
			 code, status, APP_VERSION_STRING, (long)atomic_get(&current_ota_phase),
			 atomic_get(&current_network_healthy) != 0 ? "true" : "false",
			 (unsigned long long)sequence);

	if (length > 0 && (size_t)length < sizeof(response)) {
		(void)zsock_send(client, response, (size_t)length, 0);
	}
}

static void handle_client(int client, const struct sockaddr_in *peer)
{
	uint8_t line[OTAFLEET_RECOVERY_LINE_MAX];
	struct otafleet_recovery_command command;
	size_t line_length = 0U;
	int result;
	const char *status = "rejected";
	int response_code = 400;

	k_mutex_lock(&recovery_lock, K_FOREVER);
	if (!recovery_state_ready) {
		response_code = 503;
		status = "durability_unavailable";
		goto out;
	}
	if (!source_allowed(peer)) {
		response_code = 403;
		status = "source_denied";
		goto out;
	}
	if (!rate_limit_allows()) {
		response_code = 429;
		status = "rate_limited";
		goto out;
	}
	k_mutex_unlock(&recovery_lock);
	result = read_command_line(client, line, sizeof(line), &line_length);
	if (result != 0 || otafleet_recovery_parse_command(line, line_length, &command) != 0) {
		send_response(client, 400, "invalid_command", recovery_replay.replay.last_sequence);
		return;
	}
	k_mutex_lock(&recovery_lock, K_FOREVER);
	result = otafleet_recovery_validate_window(&command, recovery_provisioning.executor_id,
						   recovery_replay.replay.last_sequence,
						   realtime_ms());
	if (result != 0 || !signature_is_valid(&command)) {
		response_code = result == -EALREADY ? 409 : 403;
		status = result == -EALREADY ? "replay_rejected" : "unauthorized";
		goto out;
	}
	if (recovery_replay.action != OTAFLEET_RECOVERY_ACTION_NONE ||
	    (command.action != OTAFLEET_RECOVERY_ACTION_HEALTH &&
	     (atomic_get(&current_ota_phase) != OTAFLEET_OTA_PHASE_IDLE ||
	      atomic_get(&pending_action) != OTAFLEET_RECOVERY_ACTION_NONE))) {
		response_code = 409;
		status = "ota_busy";
		goto out;
	}
	result = save_replay_state(&command);
	if (result != 0) {
		response_code = 503;
		status = "durability_unavailable";
		goto out;
	}
	if (command.action == OTAFLEET_RECOVERY_ACTION_HEALTH) {
		response_code = 200;
		status = "healthy";
	} else {
		atomic_set(&pending_action, command.action);
		response_code = 202;
		status = "queued";
	}
	LOG_INF("Accepted signed recovery action=%s sequence=%llu",
		otafleet_recovery_action_name(command.action),
		(unsigned long long)command.sequence);

out:
	send_response(client, response_code, status, recovery_replay.replay.last_sequence);
	k_mutex_unlock(&recovery_lock);
}

/* Own the accepted socket and TLS gate until every error path is cleaned up. */
static void serve_recovery_client(int client, const struct sockaddr_in *peer)
{
	struct timeval timeout = {.tv_sec = RECOVERY_SOCKET_TIMEOUT_SECONDS};

	if (zsock_setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
	    zsock_setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
		LOG_WRN("Recovery timeout setup failed: %d", errno);
	} else {
		handle_client(client, peer);
	}
	(void)zsock_close(client);
	otafleet_ota_tls_unlock();
}

static int create_listener(void)
{
	const sec_tag_t tags[] = {
		(sec_tag_t)recovery_provisioning.recovery_ca_tag,
		(sec_tag_t)recovery_provisioning.recovery_identity_tag,
	};
	const int verify = TLS_PEER_VERIFY_REQUIRED;
	const int reuse = 1;
	const struct timeval timeout = {.tv_sec = RECOVERY_SOCKET_TIMEOUT_SECONDS};
	struct sockaddr_in address = {
		.sin_family = AF_INET,
		.sin_port = htons(recovery_provisioning.recovery_port),
		.sin_addr = {.s_addr = INADDR_ANY},
	};
	int listener = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TLS_1_2);

	if (listener < 0 ||
	    zsock_setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
	    zsock_setsockopt(listener, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
	    zsock_setsockopt(listener, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0 ||
	    zsock_setsockopt(listener, SOL_TLS, TLS_PEER_VERIFY, &verify, sizeof(verify)) < 0 ||
	    zsock_setsockopt(listener, SOL_TLS, TLS_SEC_TAG_LIST, tags, sizeof(tags)) < 0 ||
	    zsock_bind(listener, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    zsock_listen(listener, 1) < 0) {
		int result = -errno;

		if (listener >= 0) {
			(void)zsock_close(listener);
		}
		return result;
	}
	return listener;
}

static void recovery_listener(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		int listener = create_listener();

		if (listener < 0) {
			LOG_ERR("Recovery listener setup failed: %d", listener);
			k_sleep(K_SECONDS(10));
			continue;
		}
		LOG_INF("mTLS recovery listener active on provisioned port %u",
			recovery_provisioning.recovery_port);
		for (;;) {
			struct zsock_pollfd event = {
				.fd = listener,
				.events = ZSOCK_POLLIN,
			};
			struct sockaddr_in peer;
			socklen_t peer_length = sizeof(peer);
			int client;

			if (zsock_poll(&event, 1, 1000) <= 0 ||
			    (event.revents & ZSOCK_POLLIN) == 0) {
				continue;
			}
			if (otafleet_ota_tls_lock() != 0) {
				continue;
			}
			client = zsock_accept(listener, (struct sockaddr *)&peer, &peer_length);

			if (client < 0) {
				LOG_WRN("Recovery accept failed: %d", errno);
				otafleet_ota_tls_unlock();
				break;
			}
			serve_recovery_client(client, &peer);
		}
		(void)zsock_close(listener);
		k_sleep(K_SECONDS(2));
	}
}

int otafleet_ota_recovery_init(const struct otafleet_ota_provisioning *provisioning)
{
	if (provisioning == NULL) {
		return -EINVAL;
	}
	k_mutex_lock(&recovery_lock, K_FOREVER);
	recovery_provisioning = *provisioning;
	recovery_state_ready = false;
	int result = load_replay_state();
	if (result == 0) {
		result = reconcile_pending_action();
	}
	recovery_state_ready = result == 0;
	k_mutex_unlock(&recovery_lock);
	if (result != 0) {
		return result;
	}
	if (!provisioning->recovery_enabled) {
		LOG_INF("Network recovery listener is disabled by provisioning");
		return 0;
	}
	k_thread_create(&recovery_thread, recovery_thread_stack,
			K_THREAD_STACK_SIZEOF(recovery_thread_stack), recovery_listener, NULL, NULL,
			NULL, K_PRIO_PREEMPT(RECOVERY_THREAD_PRIORITY), 0, K_NO_WAIT);
	k_thread_name_set(&recovery_thread, "otafleet-recovery");
	return 0;
}

void otafleet_ota_recovery_set_status(uint32_t ota_phase, bool network_healthy)
{
	atomic_set(&current_ota_phase, (atomic_val_t)ota_phase);
	atomic_set(&current_network_healthy, network_healthy ? 1 : 0);
}

enum otafleet_recovery_action otafleet_ota_recovery_take_action(void)
{
	enum otafleet_recovery_action action;

	k_mutex_lock(&recovery_lock, K_FOREVER);
	action = recovery_state_ready && recovery_replay.action != OTAFLEET_RECOVERY_ACTION_NONE
			 ? (enum otafleet_recovery_action)recovery_replay.action
			 : (enum otafleet_recovery_action)atomic_set(&pending_action,
								     OTAFLEET_RECOVERY_ACTION_NONE);
	k_mutex_unlock(&recovery_lock);
	return action;
}

/* Serialize normal OTA admission with acceptance of a recovery receipt.
 * The main loop still polls/sends liveness while a failed recovery retries.
 */
int otafleet_ota_recovery_begin_ota(void)
{
	int result = 0;

	k_mutex_lock(&recovery_lock, K_FOREVER);
	if (!recovery_state_ready) {
		result = -EIO;
	} else if (recovery_replay.action != OTAFLEET_RECOVERY_ACTION_NONE ||
		   atomic_get(&pending_action) != OTAFLEET_RECOVERY_ACTION_NONE ||
		   atomic_get(&current_ota_phase) != OTAFLEET_OTA_PHASE_IDLE) {
		result = -EBUSY;
	} else {
		atomic_set(&current_ota_phase, OTAFLEET_OTA_PHASE_ACCEPTED);
	}
	k_mutex_unlock(&recovery_lock);
	return result;
}

int otafleet_ota_recovery_validate_target(void)
{
	uint8_t running[OTAFLEET_ROLLBACK_FINGERPRINT_SIZE];
	size_t offset;
	int result = 0;

	k_mutex_lock(&recovery_lock, K_FOREVER);
	if (recovery_state_ready && recovery_replay.action == OTAFLEET_RECOVERY_ACTION_ROLLBACK) {
		result = running_fingerprint(running);
		if (result == 0 && memcmp(running, recovery_replay.origin, sizeof(running)) != 0) {
			result = -ESTALE;
		}
		if (result == 0) {
			result = otafleet_image_fingerprint_flash_resolve(
				PARTITION_ID(slot1_partition), recovery_replay.target, &offset);
		}
	}
	k_mutex_unlock(&recovery_lock);
	return result;
}

int otafleet_ota_tls_lock(void)
{
	return k_mutex_lock(&tls_gate, RECOVERY_TLS_GATE_WAIT);
}

int otafleet_ota_tls_lock_timeout(uint32_t timeout_ms)
{
	return timeout_ms == 0U ? -ETIMEDOUT : k_mutex_lock(&tls_gate, K_MSEC(timeout_ms));
}

void otafleet_ota_tls_unlock(void)
{
	k_mutex_unlock(&tls_gate);
}

static int shell_status(const struct shell *shell, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(shell, "version=%s ota_phase=%ld network=%s recovery=%s status_led=%s",
		    APP_VERSION_STRING, (long)atomic_get(&current_ota_phase),
		    atomic_get(&current_network_healthy) != 0 ? "healthy" : "down",
		    recovery_provisioning.recovery_enabled ? "mtls" : "disabled",
		    otafleet_status_led_name());
	return 0;
}

static int queue_physical_action(const struct shell *shell, size_t argc, char **argv,
				 enum otafleet_recovery_action action)
{
	if (argc != 2U || strcmp(argv[1], "CONFIRM") != 0) {
		shell_error(shell, "physical confirmation required: %s CONFIRM",
			    otafleet_recovery_action_name(action));
		return -EINVAL;
	}
	k_mutex_lock(&recovery_lock, K_FOREVER);
	if ((recovery_state_ready && recovery_replay.action != OTAFLEET_RECOVERY_ACTION_NONE) ||
	    atomic_get(&current_ota_phase) != OTAFLEET_OTA_PHASE_IDLE ||
	    !atomic_cas(&pending_action, OTAFLEET_RECOVERY_ACTION_NONE, action)) {
		k_mutex_unlock(&recovery_lock);
		shell_error(shell, "OTA control path is busy");
		return -EBUSY;
	}
	k_mutex_unlock(&recovery_lock);
	shell_print(shell, "%s queued", otafleet_recovery_action_name(action));
	return 0;
}

static int shell_reboot(const struct shell *shell, size_t argc, char **argv)
{
	return queue_physical_action(shell, argc, argv, OTAFLEET_RECOVERY_ACTION_REBOOT);
}

static int shell_rollback(const struct shell *shell, size_t argc, char **argv)
{
	return queue_physical_action(shell, argc, argv, OTAFLEET_RECOVERY_ACTION_ROLLBACK);
}

SHELL_STATIC_SUBCMD_SET_CREATE(
	otafleet_recovery_commands,
	SHELL_CMD_ARG(status, NULL, "Show bounded OTA/recovery status", shell_status, 1, 0),
	SHELL_CMD_ARG(reboot, NULL, "Queue reboot: reboot CONFIRM", shell_reboot, 2, 0),
	SHELL_CMD_ARG(rollback, NULL, "Queue MCUboot rollback: rollback CONFIRM", shell_rollback, 2,
		      0),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(otafleet, &otafleet_recovery_commands, "Physical OTAFleet recovery commands",
		   NULL);
