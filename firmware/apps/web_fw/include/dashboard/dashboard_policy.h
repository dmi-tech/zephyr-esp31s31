/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OTAFLEET_ESP32S3_DASHBOARD_POLICY_H
#define OTAFLEET_ESP32S3_DASHBOARD_POLICY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The health probe is process-local; it must never use the OTA uplink. */
#define OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS "127.0.0.1"

bool dashboard_request_allowed(const char *method);
int dashboard_status_json(char *out, size_t size, const char *model, int64_t uptime_ms,
			  bool connected, const char *ipv4);
bool dashboard_health_fresh(bool started, int64_t now, int64_t last_success, int64_t max_age);
#endif
