/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "robot_profile.h"
#include <zephyr/sys/atomic.h>
bool dmis31_update(const struct robot_profile *profile, const atomic_t *cancel);
