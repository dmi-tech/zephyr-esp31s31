/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "robot_profile.h"
#include "network_access.h"

/* Monotonic milestones. Each socket must succeed for the same DNS result. */
enum probe_stage { PROBE_READY, PROBE_ADDRESS, PROBE_DNS, PROBE_TCP, PROBE_TLS };
struct probe_result {
    enum probe_stage stage;
    int error;
    uint32_t at_ms[PROBE_TLS + 1];
};
extern struct probe_result ethernet_result;
void probe_mark(enum probe_stage stage);
bool link_prepare(struct robot_profile *profile);
bool link_probe_tls(const struct robot_profile *profile);
void rx_trace_finish(const struct probe_result *result);
