/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_OTA_CONTRACT_H_
#define OTAFLEET_ESP32S3_OTA_CONTRACT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTAFLEET_OTA_SCHEMA "dmi.otafleet.ota-executor-request.v2"
#ifndef CONFIG_OTAFLEET_OTA_ROUTE_KIND
#define CONFIG_OTAFLEET_OTA_ROUTE_KIND "direct_ethernet"
#endif
#ifndef CONFIG_OTAFLEET_OTA_MANIFEST_PROTOCOL
#define CONFIG_OTAFLEET_OTA_MANIFEST_PROTOCOL "ethernet"
#endif
#define OTAFLEET_OTA_DIRECT_ROUTE_KIND CONFIG_OTAFLEET_OTA_ROUTE_KIND
#define OTAFLEET_OTA_MANIFEST_PROTOCOL CONFIG_OTAFLEET_OTA_MANIFEST_PROTOCOL
#define OTAFLEET_OTA_DIRECT_TRANSPORT  "https"
#define OTAFLEET_OTA_SHA256_HEX_LEN    64U

#define OTAFLEET_OTA_ID_MAX   64U
#define OTAFLEET_OTA_FILE_MAX 96U
#define OTAFLEET_OTA_URL_MAX  384U
/*
 * Gateway executor cursors are opaque and the v2 API permits up to 1024
 * characters. Keep room for the terminating NUL instead of assuming a UUID-
 * sized cursor: the production cursor currently includes tenant, executor,
 * sequence, and an authentication tag.
 */
#ifndef OTAFLEET_OTA_CURSOR_MAX
#define OTAFLEET_OTA_CURSOR_MAX 1025U
#endif

#define OTAFLEET_OTA_TOKEN_MAX        128U
#define OTAFLEET_OTA_ENDPOINT_REF_MAX 256U
#define OTAFLEET_OTA_VERSION_MAX      128U

struct otafleet_ota_route_snapshot {
	char route_id[OTAFLEET_OTA_ID_MAX];
	uint64_t route_version;
	char target_node_id[OTAFLEET_OTA_ID_MAX];
	char executor_node_id[OTAFLEET_OTA_ID_MAX];
	char route_kind[32];
	char transport[24];
	char profile_id[OTAFLEET_OTA_TOKEN_MAX];
	uint64_t profile_version;
	char profile_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char resource_domain[OTAFLEET_OTA_TOKEN_MAX];
	char endpoint_ref[OTAFLEET_OTA_ENDPOINT_REF_MAX];
	bool recovery_only;
};

struct otafleet_ota_artifact {
	char file[OTAFLEET_OTA_FILE_MAX];
	char sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char url[OTAFLEET_OTA_URL_MAX];
	uint32_t size;
};

struct otafleet_ota_request {
	char schema[48];
	char transaction_id[OTAFLEET_OTA_ID_MAX];
	char source[16];
	char correlation_id[OTAFLEET_OTA_ID_MAX];
	char idempotency_key[OTAFLEET_OTA_ID_MAX];
	char cursor[OTAFLEET_OTA_CURSOR_MAX];
	int64_t created_at_ms;
	int64_t expires_at_ms;
	struct otafleet_ota_route_snapshot route;
	char route_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	char request_sha256[OTAFLEET_OTA_SHA256_HEX_LEN + 1U];
	struct otafleet_ota_artifact artifact;
	char from_version[OTAFLEET_OTA_VERSION_MAX];
	char target_version[OTAFLEET_OTA_VERSION_MAX];
};

struct otafleet_ota_replay_state {
	char last_transaction_id[OTAFLEET_OTA_ID_MAX];
	char last_idempotency_key[OTAFLEET_OTA_ID_MAX];
};

enum otafleet_ota_validation {
	OTAFLEET_OTA_VALID = 0,
	OTAFLEET_OTA_INVALID_ARGUMENT = -1,
	OTAFLEET_OTA_INVALID_SCHEMA = -2,
	OTAFLEET_OTA_WRONG_EXECUTOR = -3,
	OTAFLEET_OTA_INVALID_ROUTE = -4,
	OTAFLEET_OTA_EXPIRED = -5,
	OTAFLEET_OTA_NOT_YET_VALID = -6,
	OTAFLEET_OTA_REPLAY = -7,
	OTAFLEET_OTA_INVALID_ARTIFACT = -8,
	OTAFLEET_OTA_INSECURE_ARTIFACT = -9,
	OTAFLEET_OTA_ARTIFACT_TOO_LARGE = -10,
	OTAFLEET_OTA_INVALID_SIGNATURE = -11,
	OTAFLEET_OTA_INVALID_VERSION = -12,
	OTAFLEET_OTA_REMOTE_DOWNGRADE = -13,
	OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED = -14,
};

/* Built solely from integrity-protected durable state after local recovery;
 * this is not a remote downgrade command format. */
struct otafleet_ota_local_rollback_proof {
	const struct otafleet_ota_request *candidate;
	const uint8_t *candidate_signature;
	size_t candidate_signature_len;
	const char *prior_version;
	const char *prior_artifact_sha256;
	int64_t candidate_armed_at_ms;
	int64_t candidate_failed_at_ms;
	bool candidate_failed;
};

typedef bool (*otafleet_ota_signature_verify_fn)(const uint8_t *canonical, size_t canonical_len,
						 const uint8_t *signature, size_t signature_len,
						 void *context);

int otafleet_ota_canonical_route(const struct otafleet_ota_route_snapshot *route, char *output,
				 size_t output_size);

bool otafleet_ota_artifact_url_allowed(const char *url, const char *provisioned_host);

/* Validate syntax for upgrade, downgrade or reinstall. Signature and durable
 * source validation are still required before installation. */
enum otafleet_ota_validation otafleet_ota_validate_version_transition(const char *from_version,
								      const char *target_version);

/* Bind the signed source to durable installed state. Known sources permit
 * either direction; unreported bootstrap remains monotonic. */
enum otafleet_ota_validation
otafleet_ota_validate_durable_version_transition(const struct otafleet_ota_request *request,
						 const char *installed_version);

enum otafleet_ota_validation
otafleet_ota_authorize_local_rollback(const struct otafleet_ota_local_rollback_proof *proof);

enum otafleet_ota_validation otafleet_ota_validate_request(
	const struct otafleet_ota_request *request, const char *provisioned_executor_id,
	const struct otafleet_ota_replay_state *replay, int64_t trusted_now_ms,
	uint32_t secondary_slot_capacity, bool route_digest_valid, const uint8_t *signed_manifest,
	size_t signed_manifest_length, const uint8_t *signature, size_t signature_len,
	otafleet_ota_signature_verify_fn verify, void *verify_context);

#ifdef __cplusplus
}
#endif

#endif /* OTAFLEET_ESP32S3_OTA_CONTRACT_H_ */
