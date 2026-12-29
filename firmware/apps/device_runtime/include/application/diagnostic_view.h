/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "diagnostic_status.h"

void diagnostic_view_init(bool manual);
void diagnostic_view_update(const struct diagnostic_snapshot *state);
