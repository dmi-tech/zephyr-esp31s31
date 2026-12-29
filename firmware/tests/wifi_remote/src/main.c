/* Exercise the real pinned Zephyr JSON/base64 decoder, not a mock parser. */
#include <zephyr/ztest.h>
#include "../../../apps/device_runtime/src/network/ota_wifi_remote.c"

static int staged;
static int stage_error;
static struct otafleet_wifi_profile received;
static bool confirmed = true;
static int status_error = -EAGAIN;
static uint32_t status_phase;
static int transport_result = -ENOMSG;
static int transport_calls;
static char report_body[768];
static const char *transport_body;

bool boot_is_img_confirmed(void)
{
	return confirmed;
}
int otafleet_wifi_runtime_transaction_status(uint32_t *revision, uint32_t *phase,
					     struct otafleet_wifi_profile *active,
					     char id[OTAFLEET_WIFI_TRANSACTION_ID_SIZE])
{
	if (status_error != 0) {
		return status_error;
	}
	*revision = 3;
	*phase = status_phase;
	memset(active, 0, sizeof(*active));
	strcpy(active->ssid, "test-network");
	strcpy(active->dns, "");
	memset(id, 0, OTAFLEET_WIFI_TRANSACTION_ID_SIZE);
	return 0;
}
int otafleet_wifi_transport_sync(const struct otafleet_ota_provisioning *p, const char *body,
				 char *response, size_t capacity, size_t *length)
{
	(void)p;
	(void)response;
	(void)capacity;
	(void)length;
	++transport_calls;
	strcpy(report_body, body);
	otafleet_wifi_remote_transport_observe(OTAFLEET_WIFI_SYNC_HTTP,
					       transport_result == -ENOMSG ? 204
					       : transport_result == 0     ? 200
									   : 503);
	if (transport_result == 0) {
		zassert_true(strlen(transport_body) < capacity);
		strcpy(response, transport_body);
		*length = strlen(transport_body);
	}
	return transport_result;
}
int otafleet_wifi_runtime_stage_transaction(const struct otafleet_wifi_profile *profile,
					    uint32_t revision, const char *id)
{
	zassert_equal(revision, 3U);
	zassert_equal(strcmp(id, "77777777-7777-4777-8777-777777777777"), 0);
	if (!otafleet_wifi_profile_valid(profile)) {
		return -EINVAL;
	}
	if (stage_error != 0) {
		return stage_error;
	}
	received = *profile;
	++staged;
	return 0;
}

static const char valid[] =
	"{\"schema\":\"dmi.otafleet.wifi-control.v1\","
	"\"transaction_id\":\"77777777-7777-4777-8777-777777777777\",\"expected_revision\":3,"
	"\"ssid_b64\":\"bmV3LW5ldHdvcms=\",\"psk_b64\":\"dGVzdC1wYXNzd29yZA==\",\"dns\":\"\",\"dns_"
	"fallback\":\"\"}";

ZTEST(wifi_remote, test_canonical_command_and_stale_revision)
{
	char buffer[sizeof(valid)];
	memcpy(buffer, valid, sizeof(valid));
	staged = 0;
	stage_error = 0;
	zassert_equal(apply_response(buffer, strlen(buffer)), 0);
	zassert_equal(staged, 1);
	zassert_equal(strcmp(received.ssid, "new-network"), 0);
	zassert_equal(received.psk_length, 13U);
	zassert_mem_equal(received.psk, "test-password", 13U);
	memcpy(buffer, valid, sizeof(valid));
	stage_error = -ESTALE;
	zassert_equal(apply_response(buffer, strlen(buffer)), -ESTALE);
	zassert_equal(staged, 1);
	stage_error = 0;
}

ZTEST(wifi_remote, test_incomplete_and_malformed_commands_never_stage)
{
	const char *invalid[] = {
		"{}", "null", "{\"schema\":\"wrong\"}",
		"{\"schema\":\"dmi.otafleet.wifi-control.v1\",\"expected_revision\":4294967296}"};
	for (size_t i = 0; i < ARRAY_SIZE(invalid); ++i) {
		char buffer[768];
		strcpy(buffer, invalid[i]);
		staged = 0;
		zassert_not_equal(apply_response(buffer, strlen(buffer)), 0);
		zassert_equal(staged, 0);
	}
	char buffer[sizeof(valid)];
	memcpy(buffer, valid, sizeof(valid));
	staged = 0;
	char *psk = strstr(buffer, "dGVzdC1wYXNzd29yZA==");
	psk[0] = '!';
	zassert_not_equal(apply_response(buffer, strlen(buffer)), 0);
	zassert_equal(staged, 0);
}

ZTEST(wifi_remote, test_report_and_bounded_diagnostics)
{
	struct otafleet_ota_provisioning p = {0};
	struct otafleet_wifi_sync_diagnostics before, after;
	otafleet_wifi_remote_diagnostics_read(&before);
	confirmed = false;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), 0);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.attempts, before.attempts);
	confirmed = true;
	status_error = -EIO;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -EIO);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_STATUS);
	zassert_equal(after.result, -EIO);
	zassert_equal(after.attempts, before.attempts + 1);
	status_error = 0;
	status_phase = OTAFLEET_WIFI_REVERTED;
	transport_result = -ENOMSG;
	transport_calls = 0;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), 0);
	zassert_equal(transport_calls, 1);
	zassert_not_null(strstr(report_body, "\"phase\":\"reverted\""));
	zassert_not_null(strstr(report_body, "\"can_stage\":true"));
	zassert_is_null(strstr(report_body, "psk"));
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.http_status, 204);
	zassert_equal(after.result, 0);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_COMPLETE);
	zassert_equal(after.successes, before.successes + 1);
	zassert_equal(otafleet_wifi_remote_sync(&p), 0);
	zassert_equal(transport_calls, 1, "due-time gate must not poll again");
	transport_result = -ETIMEDOUT;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -ETIMEDOUT);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_HTTP);
	zassert_equal(after.result, -ETIMEDOUT);
	zassert_equal(after.successes, before.successes + 1);
	status_phase = 99;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -EINVAL);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_STATUS);
	status_error = -EAGAIN;
	status_phase = 0;
}

ZTEST(wifi_remote, test_command_diagnostics_and_busy_gate)
{
	struct otafleet_ota_provisioning p = {0};
	struct otafleet_wifi_sync_diagnostics diag;
	status_error = 0;
	status_phase = OTAFLEET_WIFI_STABLE;
	confirmed = true;
	transport_result = 0;
	transport_body = valid;
	stage_error = 0;
	staged = 0;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), 1);
	zassert_equal(staged, 1);
	otafleet_wifi_remote_diagnostics_read(&diag);
	zassert_equal(diag.http_status, 200);
	zassert_equal(diag.stage, OTAFLEET_WIFI_SYNC_COMPLETE);
	uint32_t successes = diag.successes;
	stage_error = -ESTALE;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -ESTALE);
	otafleet_wifi_remote_diagnostics_read(&diag);
	zassert_equal(diag.stage, OTAFLEET_WIFI_SYNC_APPLY);
	zassert_equal(diag.successes, successes);
	stage_error = 0;
	transport_body = "{}";
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -EINVAL);
	zassert_equal(staged, 1);
	status_phase = OTAFLEET_WIFI_TRYING;
	transport_body = valid;
	next_sync = 0;
	zassert_equal(otafleet_wifi_remote_sync(&p), -EBUSY);
	zassert_not_null(strstr(report_body, "\"can_stage\":false"));
	zassert_equal(staged, 1);
	otafleet_wifi_remote_diagnostics_read(&diag);
	zassert_equal(diag.stage, OTAFLEET_WIFI_SYNC_APPLY);
	zassert_equal(diag.result, -EBUSY);
	/* The snapshot is a fixed numeric record, never a secret-bearing payload. */
	zassert_equal(sizeof(diag), 6 * sizeof(uint32_t));
	status_error = -EAGAIN;
	status_phase = 0;
	transport_result = -ENOMSG;
}

ZTEST(wifi_remote, test_diagnostics_counters_and_elapsed_saturate)
{
	struct otafleet_wifi_sync_diagnostics before, after;
	otafleet_wifi_remote_diagnostics_read(&before);
	/* White-box boundary injection affects only the local numeric snapshot.
	 * Never wait 49 days or issue billions of requests to exercise saturation. */
	diagnostics.attempts = UINT32_MAX;
	diagnostics.successes = UINT32_MAX;
	diagnostics_begin();
	zassert_equal(diagnostics_finish(0, k_uptime_get() - (int64_t)UINT32_MAX - 42), 0);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.attempts, UINT32_MAX);
	zassert_equal(after.successes, UINT32_MAX);
	zassert_equal(after.elapsed_ms, UINT32_MAX);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_COMPLETE);
	zassert_equal(after.result, 0);
	/* A failing attempt does not count as successful or erase its last stage. */
	diagnostics_begin();
	zassert_equal(diagnostics_finish(-EIO, k_uptime_get()), -EIO);
	otafleet_wifi_remote_diagnostics_read(&after);
	zassert_equal(after.successes, UINT32_MAX);
	zassert_equal(after.stage, OTAFLEET_WIFI_SYNC_STATUS);
	zassert_equal(after.result, -EIO);
	diagnostics = before;
}

ZTEST_SUITE(wifi_remote, NULL, NULL, NULL, NULL, NULL);
