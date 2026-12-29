/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <limits.h>

#include <boot/ota_test_boot_deadline.h>

void otafleet_ota_test_boot_deadline_start(struct otafleet_ota_test_boot_deadline *deadline,
					   int64_t monotonic_now_ms, int64_t timeout_ms)
{
	deadline->armed = true;
	if (timeout_ms <= 0) {
		deadline->expires_at_ms = monotonic_now_ms;
	} else if (monotonic_now_ms > INT64_MAX - timeout_ms) {
		deadline->expires_at_ms = INT64_MAX;
	} else {
		deadline->expires_at_ms = monotonic_now_ms + timeout_ms;
	}
}

bool otafleet_ota_test_boot_deadline_expired(const struct otafleet_ota_test_boot_deadline *deadline,
					     int64_t monotonic_now_ms)
{
	return deadline->armed && monotonic_now_ms >= deadline->expires_at_ms;
}

int64_t
otafleet_ota_test_boot_deadline_remaining_ms(const struct otafleet_ota_test_boot_deadline *deadline,
					     int64_t monotonic_now_ms)
{
	if (!deadline->armed) {
		return INT64_MAX;
	}
	if (monotonic_now_ms >= deadline->expires_at_ms) {
		return 0;
	}
	return deadline->expires_at_ms - monotonic_now_ms;
}

int64_t otafleet_ota_test_boot_deadline_clamp_wait_ms(
	const struct otafleet_ota_test_boot_deadline *deadline, int64_t monotonic_now_ms,
	int64_t requested_wait_ms)
{
	int64_t remaining =
		otafleet_ota_test_boot_deadline_remaining_ms(deadline, monotonic_now_ms);

	if (requested_wait_ms <= 0 || remaining == 0) {
		return 0;
	}
	return requested_wait_ms < remaining ? requested_wait_ms : remaining;
}
