/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>

/* Returns NULL on start, otherwise a short diagnostic safe to display. */
const char *access_start(void);
bool access_carrier(void);
bool link_online(void);
#ifdef CONFIG_DMIS31_LINK_CHECK
const char *link_wait_status(void);
#endif
#ifdef CONFIG_DMIS31_RX_TRACE
void access_trace_start(void);
#endif
#ifdef CONFIG_WIFI
#include "robot_profile.h"
bool access_wifi_connect(const struct robot_profile *profile);
#endif
