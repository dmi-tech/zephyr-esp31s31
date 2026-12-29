/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <ota_contract.h>
#include <ota_durable_state.h>
#include <ota_ed25519.h>
#include <ota_recovery_policy.h>

#define NOW_MS      INT64_C(1787623200000)
#define EXECUTOR_ID "11111111-1111-4111-8111-111111111111"

static bool signature_result;

static bool verify_signature(const uint8_t *manifest, size_t manifest_length,
			     const uint8_t *signature, size_t signature_length, void *context)
{
	(void)context;
	return manifest != NULL && manifest_length == strlen("{\"signed\":true}") &&
	       memcmp(manifest, "{\"signed\":true}", manifest_length) == 0 && signature != NULL &&
	       signature_length == 64U && signature_result;
}

static struct otafleet_ota_request valid_request(void)
{
	struct otafleet_ota_request request = {0};

	(void)snprintf(request.schema, sizeof(request.schema), "%s", OTAFLEET_OTA_SCHEMA);
	(void)snprintf(request.transaction_id, sizeof(request.transaction_id),
		       "33333333-3333-4333-8333-333333333333");
	(void)snprintf(request.source, sizeof(request.source), "cloud");
	(void)snprintf(request.correlation_id, sizeof(request.correlation_id),
		       "44444444-4444-4444-8444-444444444444");
	(void)snprintf(request.idempotency_key, sizeof(request.idempotency_key),
		       "55555555-5555-4555-8555-555555555555");
	(void)snprintf(request.cursor, sizeof(request.cursor), "opaque-cursor-42");
	request.created_at_ms = NOW_MS - 1000;
	request.expires_at_ms = NOW_MS + 60000;
	(void)snprintf(request.route.route_id, sizeof(request.route.route_id),
		       "22222222-2222-4222-8222-222222222222");
	request.route.route_version = 3U;
	(void)snprintf(request.route.target_node_id, sizeof(request.route.target_node_id),
		       EXECUTOR_ID);
	(void)snprintf(request.route.executor_node_id, sizeof(request.route.executor_node_id),
		       EXECUTOR_ID);
	(void)snprintf(request.route.route_kind, sizeof(request.route.route_kind), "%s",
		       OTAFLEET_OTA_DIRECT_ROUTE_KIND);
	(void)snprintf(request.route.transport, sizeof(request.route.transport), "%s",
		       OTAFLEET_OTA_DIRECT_TRANSPORT);
	(void)snprintf(request.route.profile_id, sizeof(request.route.profile_id),
		       "stm32h573-direct");
	request.route.profile_version = 7U;
	(void)snprintf(request.route.profile_sha256, sizeof(request.route.profile_sha256),
		       "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	(void)snprintf(request.route.resource_domain, sizeof(request.route.resource_domain),
		       "https:stm32-prod-001");
	(void)snprintf(request.route.endpoint_ref, sizeof(request.route.endpoint_ref),
		       "device-settings:otafleet-cloud");
	request.route.recovery_only = false;
	(void)snprintf(request.route_sha256, sizeof(request.route_sha256),
		       "6103c0df9fb905044ce5e9bd1a869a7e26ae284e3d661f08c32654f1ebf199a5");
	(void)snprintf(request.request_sha256, sizeof(request.request_sha256),
		       "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
	(void)snprintf(request.artifact.file, sizeof(request.artifact.file),
		       "otafleet-stm32-2.12.0.signed.bin");
	(void)snprintf(request.artifact.sha256, sizeof(request.artifact.sha256),
		       "89f5fad49af5e870b2a2306844b110304804bcbd543400e84bd8b08e48bbc024");
	(void)snprintf(request.artifact.url, sizeof(request.artifact.url),
		       "https://artifact.example.test/repository/stm32/image.bin?token=a%%22b");
	request.artifact.size = 36368U;
	(void)snprintf(request.from_version, sizeof(request.from_version), "0.9.0");
	(void)snprintf(request.target_version, sizeof(request.target_version), "2.12.0");
	return request;
}

static enum otafleet_ota_validation validate_at(const struct otafleet_ota_request *request,
						const struct otafleet_ota_replay_state *replay,
						int64_t trusted_now_ms)
{
	static const uint8_t manifest[] = "{\"signed\":true}";
	uint8_t signature[64] = {0};

	signature_result = true;
	return otafleet_ota_validate_request(request, EXECUTOR_ID, replay, trusted_now_ms, 0xb0000U,
					     true, manifest, sizeof(manifest) - 1U, signature,
					     sizeof(signature), verify_signature, NULL);
}

static enum otafleet_ota_validation validate(const struct otafleet_ota_request *request,
					     const struct otafleet_ota_replay_state *replay)
{
	return validate_at(request, replay, NOW_MS);
}

static void test_canonical_route_is_stable(void)
{
	struct otafleet_ota_request request = valid_request();
	char canonical[1024];
	const char *expected =
		"{\"route_id\":\"22222222-2222-4222-8222-222222222222\",\"route_version\":3,"
		"\"target_node_id\":\"11111111-1111-4111-8111-111111111111\","
		"\"executor_node_id\":\"11111111-1111-4111-8111-111111111111\","
		"\"route_kind\":\"direct_ethernet\",\"transport\":\"https\","
		"\"profile_id\":\"stm32h573-direct\",\"profile_version\":7,"
		"\"profile_sha256\":"
		"\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
		"\"resource_domain\":\"https:stm32-prod-001\","
		"\"endpoint_ref\":\"device-settings:otafleet-cloud\",\"recovery_only\":false}";

	assert(otafleet_ota_canonical_route(&request.route, canonical, sizeof(canonical)) > 0);
	assert(strcmp(canonical, expected) == 0);
	assert(otafleet_ota_canonical_route(&request.route, canonical, 32U) < 0);
}

static void test_valid_direct_request_is_accepted(void)
{
	struct otafleet_ota_request request = valid_request();

	assert(validate(&request, NULL) == OTAFLEET_OTA_VALID);
}

static void test_selected_downgrade_and_local_proof_is_bound(void)
{
	struct otafleet_ota_request candidate = valid_request();
	uint8_t signature[64] = {0};
	struct otafleet_ota_local_rollback_proof proof = {
		.candidate = &candidate,
		.candidate_signature = signature,
		.candidate_signature_len = sizeof(signature),
		.prior_version = "0.9.0",
		.prior_artifact_sha256 =
			"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
		.candidate_armed_at_ms = NOW_MS,
		.candidate_failed_at_ms = NOW_MS + 1000,
		.candidate_failed = true,
	};

	assert(otafleet_ota_validate_durable_version_transition(&candidate, "0.9.0") ==
	       OTAFLEET_OTA_VALID);
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "0.8.0") ==
	       OTAFLEET_OTA_INVALID_VERSION);
	(void)snprintf(candidate.from_version, sizeof(candidate.from_version), "unreported");
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "0.9.0") ==
	       OTAFLEET_OTA_VALID);
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "9.0.0") ==
	       OTAFLEET_OTA_REMOTE_DOWNGRADE);
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "invalid") ==
	       OTAFLEET_OTA_INVALID_VERSION);
	(void)snprintf(candidate.from_version, sizeof(candidate.from_version), "2.12.0");
	(void)snprintf(candidate.target_version, sizeof(candidate.target_version), "2.11.0");
	assert(validate(&candidate, NULL) == OTAFLEET_OTA_VALID);

	candidate = valid_request();
	assert(otafleet_ota_authorize_local_rollback(&proof) == OTAFLEET_OTA_VALID);
	(void)snprintf(candidate.from_version, sizeof(candidate.from_version), "unreported");
	assert(otafleet_ota_authorize_local_rollback(&proof) == OTAFLEET_OTA_VALID);
	proof.prior_version = "9.0.0";
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
	proof.prior_version = "0.9.0";
	candidate = valid_request();
	proof.candidate_signature_len = sizeof(signature) - 1U;
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
	proof.candidate_signature_len = sizeof(signature);
	proof.candidate_failed = false;
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
	proof.candidate_failed = true;
	proof.candidate_armed_at_ms = candidate.expires_at_ms;
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
	proof.candidate_armed_at_ms = NOW_MS;
	proof.prior_version = "0.8.0";
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
	proof.prior_version = "0.9.0";
	proof.prior_artifact_sha256 = candidate.artifact.sha256;
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
}

static void test_route_and_identity_fail_closed(void)
{
	struct otafleet_ota_request request = valid_request();
	static const uint8_t manifest[] = "{\"signed\":true}";
	uint8_t signature[64] = {0};

	(void)snprintf(request.route.target_node_id, sizeof(request.route.target_node_id),
		       "66666666-6666-4666-8666-666666666666");
	assert(validate(&request, NULL) == OTAFLEET_OTA_WRONG_EXECUTOR);

	request = valid_request();
	(void)snprintf(request.route.route_kind, sizeof(request.route.route_kind),
		       "gateway_ethernet");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	request.route.recovery_only = true;
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	(void)snprintf(request.route.resource_domain, sizeof(request.route.resource_domain),
		       "udp:stm32-prod-001");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	(void)snprintf(request.route.resource_domain, sizeof(request.route.resource_domain),
		       "https:11111111-1111-4111-8111-111111111111");
	assert(validate(&request, NULL) == OTAFLEET_OTA_VALID);

	request = valid_request();
	(void)snprintf(request.route.resource_domain, sizeof(request.route.resource_domain),
		       "https:192.0.2.10");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	(void)snprintf(request.route.resource_domain, sizeof(request.route.resource_domain),
		       "https:192.0.2.10/24");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	(void)snprintf(request.route.endpoint_ref, sizeof(request.route.endpoint_ref),
		       "device-settings:192.0.2.10");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	(void)snprintf(request.route.profile_id, sizeof(request.route.profile_id), "stm32/direct");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ROUTE);

	request = valid_request();
	assert(otafleet_ota_validate_request(&request, "", NULL, NOW_MS, 0xb0000U, true, manifest,
					     sizeof(manifest) - 1U, signature, sizeof(signature),
					     verify_signature,
					     NULL) == OTAFLEET_OTA_INVALID_ARGUMENT);
}

static void test_route_digest_must_be_verified(void)
{
	struct otafleet_ota_request request = valid_request();
	static const uint8_t manifest[] = "{\"signed\":true}";
	uint8_t signature[64] = {0};

	signature_result = true;
	assert(otafleet_ota_validate_request(&request, EXECUTOR_ID, NULL, NOW_MS, 0xb0000U, false,
					     manifest, sizeof(manifest) - 1U, signature,
					     sizeof(signature), verify_signature,
					     NULL) == OTAFLEET_OTA_INVALID_ROUTE);
}

static void test_expiry_and_untrusted_time_are_rejected(void)
{
	struct otafleet_ota_request request = valid_request();

	request.expires_at_ms = NOW_MS;
	assert(validate(&request, NULL) == OTAFLEET_OTA_EXPIRED);

	request = valid_request();
	request.created_at_ms = NOW_MS + 300001;
	request.expires_at_ms = request.created_at_ms + 60000;
	assert(validate(&request, NULL) == OTAFLEET_OTA_NOT_YET_VALID);

	request = valid_request();
	request.expires_at_ms = INT64_MAX;
	assert(validate(&request, NULL) == OTAFLEET_OTA_EXPIRED);
}

static void test_timestamp_checks_do_not_overflow_near_int64_limit(void)
{
	struct otafleet_ota_request request = valid_request();
	struct otafleet_recovery_command command = {0};

	request.created_at_ms = INT64_MAX - 1000;
	request.expires_at_ms = INT64_MAX - 1;
	assert(validate_at(&request, NULL, INT64_MAX - 100) == OTAFLEET_OTA_VALID);

	(void)snprintf(command.executor_id, sizeof(command.executor_id), "%s", EXECUTOR_ID);
	command.sequence = 1U;
	command.issued_at_ms = INT64_MAX - 200;
	command.expires_at_ms = INT64_MAX - 1;
	assert(otafleet_recovery_validate_window(&command, EXECUTOR_ID, 0U, INT64_MAX - 100) == 0);
}

static void test_replay_is_rejected(void)
{
	struct otafleet_ota_request request = valid_request();
	struct otafleet_ota_replay_state replay = {0};

	(void)snprintf(replay.last_transaction_id, sizeof(replay.last_transaction_id), "%s",
		       request.transaction_id);
	assert(validate(&request, &replay) == OTAFLEET_OTA_REPLAY);

	replay.last_transaction_id[0] = '\0';
	(void)snprintf(replay.last_idempotency_key, sizeof(replay.last_idempotency_key), "%s",
		       request.idempotency_key);
	assert(validate(&request, &replay) == OTAFLEET_OTA_REPLAY);
}

static void test_artifact_is_bounded_and_https_only(void)
{
	struct otafleet_ota_request request = valid_request();

	(void)snprintf(request.artifact.url, sizeof(request.artifact.url),
		       "http://artifact.example.test/image.bin");
	assert(validate(&request, NULL) == OTAFLEET_OTA_INSECURE_ARTIFACT);

	request = valid_request();
	request.artifact.size = 0U;
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ARTIFACT);

	request = valid_request();
	request.artifact.size = 0xb0001U;
	assert(validate(&request, NULL) == OTAFLEET_OTA_ARTIFACT_TOO_LARGE);

	request = valid_request();
	request.artifact.sha256[63] = '\0';
	assert(validate(&request, NULL) == OTAFLEET_OTA_INVALID_ARTIFACT);
}

static void test_artifact_origin_is_provisioned_and_exact(void)
{
	assert(otafleet_ota_artifact_url_allowed(
		"https://fw.customer.example/releases/stm32.bin?token=1", "fw.customer.example"));
	assert(!otafleet_ota_artifact_url_allowed("https://evil.example/releases/stm32.bin",
						  "fw.customer.example"));
	assert(!otafleet_ota_artifact_url_allowed(
		"https://fw.customer.example:8443/releases/stm32.bin", "fw.customer.example"));
	assert(!otafleet_ota_artifact_url_allowed("https://192.0.2.10/releases/stm32.bin",
						  "192.0.2.10"));
	assert(!otafleet_ota_artifact_url_allowed(
		"https://user@fw.customer.example/releases/stm32.bin", "fw.customer.example"));
}

static void test_public_private_artifact_origins_are_not_interchangeable(void)
{
	const char *public_host = "fw.dmi.io.vn";
	const char *private_host = "fw.dmi.com.vn";
	const char *public_url = "https://fw.dmi.io.vn/otafleet-artifacts/artifacts/"
				 "production-quick-components/image";
	const char *private_url = "https://fw.dmi.com.vn/otafleet-artifacts/artifacts/"
				  "production-quick-components/image";

	assert(otafleet_ota_artifact_url_allowed(public_url, public_host));
	assert(otafleet_ota_artifact_url_allowed(private_url, private_host));
	assert(!otafleet_ota_artifact_url_allowed(public_url, private_host));
	assert(!otafleet_ota_artifact_url_allowed(private_url, public_host));
	assert(!otafleet_ota_artifact_url_allowed("https://ota.dmi.io.vn/image", public_host));
	assert(!otafleet_ota_artifact_url_allowed("https://fw.dmi.io.vn.evil.example/image",
						  public_host));
	assert(!otafleet_ota_artifact_url_allowed("https://fw.dmi.io.vn@evil.example/image",
						  public_host));
	assert(!otafleet_ota_artifact_url_allowed("http://fw.dmi.io.vn/image", public_host));
}

static void test_signature_failure_is_rejected(void)
{
	struct otafleet_ota_request request = valid_request();
	static const uint8_t manifest[] = "{\"signed\":true}";
	uint8_t signature[64] = {0};

	signature_result = false;
	assert(otafleet_ota_validate_request(&request, EXECUTOR_ID, NULL, NOW_MS, 0xb0000U, true,
					     manifest, sizeof(manifest) - 1U, signature,
					     sizeof(signature), verify_signature,
					     NULL) == OTAFLEET_OTA_INVALID_SIGNATURE);
}

static void test_ed25519_verifier_matches_rfc8032(void)
{
	static const uint8_t public_key[32] = {
		0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
		0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6,
		0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a,
	};
	static const uint8_t signature[64] = {
		0xe5, 0x56, 0x43, 0x00, 0xc3, 0x60, 0xac, 0x72, 0x90, 0x86, 0xe2, 0xcc, 0x80,
		0x6e, 0x82, 0x8a, 0x84, 0x87, 0x7f, 0x1e, 0xb8, 0xe5, 0xd9, 0x74, 0xd8, 0x73,
		0xe0, 0x65, 0x22, 0x49, 0x01, 0x55, 0x5f, 0xb8, 0x82, 0x15, 0x90, 0xa3, 0x3b,
		0xac, 0xc6, 0x1e, 0x39, 0x70, 0x1c, 0xf9, 0xb4, 0x6b, 0xd2, 0x5b, 0xf5, 0xf0,
		0x59, 0x5b, 0xbe, 0x24, 0x65, 0x51, 0x41, 0x43, 0x8e, 0x7a, 0x10, 0x0b,
	};
	uint8_t changed[64];

	assert(otafleet_ed25519_verify_message(NULL, 0U, signature, public_key));
	memcpy(changed, signature, sizeof(changed));
	changed[0] ^= 1U;
	assert(!otafleet_ed25519_verify_message(NULL, 0U, changed, public_key));
}

static void test_durable_state_detects_corruption(void)
{
	struct otafleet_ota_durable_state state;

	otafleet_ota_state_reset(&state);
	assert(otafleet_ota_state_is_valid(&state));
	state.phase = OTAFLEET_OTA_PHASE_DOWNLOADING;
	(void)snprintf(state.active_request.transaction_id,
		       sizeof(state.active_request.transaction_id),
		       "33333333-3333-4333-8333-333333333333");
	otafleet_ota_state_seal(&state);
	assert(otafleet_ota_state_is_valid(&state));
	state.active_request.transaction_id[1] ^= 1;
	assert(!otafleet_ota_state_is_valid(&state));
}

static void test_pending_event_timestamp_is_bound_to_the_event_sequence(void)
{
	struct otafleet_ota_durable_state state;

	otafleet_ota_state_reset(&state);
	assert(state.pending_event_sequence == 0U);
	assert(state.pending_event_occurred_at[0] == '\0');

	state.pending_event_sequence = state.next_event_sequence;
	(void)snprintf(state.pending_event_occurred_at, sizeof(state.pending_event_occurred_at),
		       "2026-09-01T04:20:38Z");
	otafleet_ota_state_seal(&state);
	assert(otafleet_ota_state_is_valid(&state));

	state.pending_event_sequence++;
	otafleet_ota_state_seal(&state);
	assert(!otafleet_ota_state_is_valid(&state));

	state.pending_event_sequence = 0U;
	otafleet_ota_state_seal(&state);
	assert(!otafleet_ota_state_is_valid(&state));
}

static void test_idle_state_tracks_the_running_firmware_version(void)
{
	struct otafleet_ota_durable_state state;

	otafleet_ota_state_reset(&state);
	(void)snprintf(state.installed_version, sizeof(state.installed_version), "1.0");
	otafleet_ota_state_seal(&state);
	assert(otafleet_ota_state_reconcile_running_version(&state, "1.0.0"));
	assert(strcmp(state.installed_version, "1.0.0") == 0);
	assert(otafleet_ota_state_is_valid(&state));
	assert(!otafleet_ota_state_reconcile_running_version(&state, "1.0.0"));

	state.phase = OTAFLEET_OTA_PHASE_DOWNLOADING;
	otafleet_ota_state_seal(&state);
	assert(!otafleet_ota_state_reconcile_running_version(&state, "2.0.0"));
	assert(strcmp(state.installed_version, "1.0.0") == 0);
}

static void test_recovery_command_is_strict_and_replay_safe(void)
{
	static const char valid[] =
		"EFREC1|rollback|11111111-1111-4111-8111-111111111111|"
		"22222222-2222-4222-8222-222222222222|7|1787623190000|"
		"1787623210000|"
		"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
		"AAAAAAAAAAAAAAAAAAAAAAAA\n";
	struct otafleet_recovery_command command;
	char invalid[sizeof(valid) + 8U];

	assert(otafleet_recovery_parse_command((const uint8_t *)valid, strlen(valid), &command) ==
	       0);
	assert(command.action == OTAFLEET_RECOVERY_ACTION_ROLLBACK);
	assert(command.sequence == 7U);
	assert(command.signed_payload_length == (size_t)(strrchr(valid, '|') - valid));
	assert(otafleet_recovery_validate_window(&command, EXECUTOR_ID, 6U, NOW_MS) == 0);
	assert(otafleet_recovery_validate_window(&command, EXECUTOR_ID, 7U, NOW_MS) == -EALREADY);
	assert(otafleet_recovery_validate_window(&command, "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
						 0U, NOW_MS) == -EACCES);
	assert(otafleet_recovery_validate_window(&command, EXECUTOR_ID, 0U,
						 NOW_MS + INT64_C(30000)) == -ETIME);

	(void)snprintf(invalid, sizeof(invalid), "%s", valid);
	invalid[strlen(invalid) - 1U] = '|';
	strcat(invalid, "x\n");
	assert(otafleet_recovery_parse_command((const uint8_t *)invalid, strlen(invalid),
					       &command) != 0);
}

static void test_factory_reset_preserves_replay_ledger(void)
{
	struct otafleet_ota_durable_state state;
	struct otafleet_ota_request request = valid_request();
	struct otafleet_ota_replay_state replay = {0};

	otafleet_ota_state_reset(&state);
	state.phase = OTAFLEET_OTA_PHASE_DOWNLOADING;
	(void)snprintf(state.cursor, sizeof(state.cursor), "cursor-42");
	(void)snprintf(state.last_transaction_id, sizeof(state.last_transaction_id), "%s",
		       request.transaction_id);
	(void)snprintf(state.last_idempotency_key, sizeof(state.last_idempotency_key), "%s",
		       request.idempotency_key);
	state.next_event_sequence = 17U;
	(void)snprintf(state.event_head_sha256, sizeof(state.event_head_sha256),
		       "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	(void)snprintf(state.active_request.transaction_id,
		       sizeof(state.active_request.transaction_id),
		       "22222222-2222-4222-8222-222222222222");
	otafleet_ota_state_seal(&state);

	otafleet_ota_state_reset_transaction_preserve_replay(&state);
	assert(otafleet_ota_state_is_valid(&state));
	assert(state.phase == OTAFLEET_OTA_PHASE_IDLE);
	assert(strcmp(state.cursor, "cursor-42") == 0);
	assert(strcmp(state.last_transaction_id, request.transaction_id) == 0);
	assert(strcmp(state.last_idempotency_key, request.idempotency_key) == 0);
	assert(state.next_event_sequence == 17U);
	assert(strcmp(state.event_head_sha256,
		      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == 0);
	assert(state.active_request.transaction_id[0] == '\0');

	/* A reset/reprovisioned board may not resurrect the accepted command that
	 * was in flight before power loss.  Keep both replay identities so either
	 * a duplicate transaction UUID or a reused idempotency key is rejected.
	 */
	(void)snprintf(replay.last_transaction_id, sizeof(replay.last_transaction_id), "%s",
		       state.last_transaction_id);
	(void)snprintf(replay.last_idempotency_key, sizeof(replay.last_idempotency_key), "%s",
		       state.last_idempotency_key);
	assert(validate(&request, &replay) == OTAFLEET_OTA_REPLAY);
	(void)snprintf(request.transaction_id, sizeof(request.transaction_id),
		       "66666666-6666-4666-8666-666666666666");
	assert(validate(&request, &replay) == OTAFLEET_OTA_REPLAY);
	(void)snprintf(request.idempotency_key, sizeof(request.idempotency_key),
		       "77777777-7777-4777-8777-777777777777");
	assert(validate(&request, &replay) == OTAFLEET_OTA_VALID);
}

static void test_install_directions_preserve_source_and_recovery_checks(void)
{
	struct otafleet_ota_request candidate = valid_request();
	uint8_t signature[64] = {0};
	struct otafleet_ota_local_rollback_proof proof = {
		.candidate = &candidate,
		.candidate_signature = signature,
		.candidate_signature_len = sizeof(signature),
		.prior_version = "1.1.4",
		.prior_artifact_sha256 =
			"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee",
		.candidate_armed_at_ms = NOW_MS,
		.candidate_failed_at_ms = NOW_MS + 1000,
		.candidate_failed = true,
	};
	const char *targets[] = {"1.1.5", "1.1.3", "1.1.4", "0.0.0", "1.1.4-rc.1"};

	(void)snprintf(candidate.from_version, sizeof(candidate.from_version), "1.1.4");
	for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
		(void)snprintf(candidate.target_version, sizeof(candidate.target_version),
			       "%s", targets[i]);
		assert(validate(&candidate, NULL) == OTAFLEET_OTA_VALID);
		assert(otafleet_ota_validate_durable_version_transition(&candidate, "1.1.4") ==
		       OTAFLEET_OTA_VALID);
		/* Local failure can restore a higher, lower or equal-version prior image. */
		assert(otafleet_ota_authorize_local_rollback(&proof) == OTAFLEET_OTA_VALID);
		proof.candidate_failed = false;
		assert(otafleet_ota_authorize_local_rollback(&proof) ==
		       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
		proof.candidate_failed = true;
	}
	(void)snprintf(candidate.target_version, sizeof(candidate.target_version), "1.1.3");
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "1.1.5") ==
	       OTAFLEET_OTA_INVALID_VERSION);
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "unreported") ==
	       OTAFLEET_OTA_INVALID_VERSION);
	(void)snprintf(candidate.from_version, sizeof(candidate.from_version), "unreported");
	assert(otafleet_ota_validate_durable_version_transition(&candidate, "1.1.4") ==
	       OTAFLEET_OTA_REMOTE_DOWNGRADE);
	assert(otafleet_ota_authorize_local_rollback(&proof) ==
	       OTAFLEET_OTA_LOCAL_ROLLBACK_UNAUTHORIZED);
}

int main(void)
{
	test_install_directions_preserve_source_and_recovery_checks();
	test_canonical_route_is_stable();
	test_valid_direct_request_is_accepted();
	test_selected_downgrade_and_local_proof_is_bound();
	test_route_and_identity_fail_closed();
	test_route_digest_must_be_verified();
	test_expiry_and_untrusted_time_are_rejected();
	test_timestamp_checks_do_not_overflow_near_int64_limit();
	test_replay_is_rejected();
	test_artifact_is_bounded_and_https_only();
	test_artifact_origin_is_provisioned_and_exact();
	test_public_private_artifact_origins_are_not_interchangeable();
	test_signature_failure_is_rejected();
	test_ed25519_verifier_matches_rfc8032();
	test_durable_state_detects_corruption();
	test_pending_event_timestamp_is_bound_to_the_event_sequence();
	test_idle_state_tracks_the_running_firmware_version();
	test_recovery_command_is_strict_and_replay_safe();
	test_factory_reset_preserves_replay_ledger();
	puts("otafleet MCU OTA contract tests: PASS");
	return 0;
}
