/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>

/* Expose transport health only. No raw data, command or write registers. */
static inline bool monitor_frame(uint16_t expected, uint32_t id, bool standard_fd, uint8_t dlc)
{
    return standard_fd && id == expected && dlc > 0 && dlc <= 15;
}

static inline int monitor_register(uint16_t address, uint16_t *value, uint32_t count, uint16_t size)
{
    if (!value) return -EINVAL;
    switch (address) {
    case 0: *value = count & UINT16_MAX; break;
    case 1: *value = size; break;
    default: return -ENOTSUP;
    }
    return 0;
}

int field_bus_init(void);
