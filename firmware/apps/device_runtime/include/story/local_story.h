/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The session owns SD access. Negative result means no complete story. */
int local_story(int card, bool (*stop)(void), void (*emit)(const char *line, unsigned ms));
