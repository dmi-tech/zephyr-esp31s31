/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Wire fields are octets. External integers are big endian. No native padding. */
struct avatar {
    uint8_t mode, idle, tint, style, voice;
};
struct robot_profile {
    uint8_t magic[4], port[2], size[2];
    struct avatar face;
    uint8_t speed, language, activity, volume, subtitles;
    char host[128], token[65], ssid[33], password[64];
    uint8_t ca[3072], crc[4];
};
_Static_assert(sizeof(struct robot_profile) == 3384, "profile v1");
bool avatar_valid(const struct avatar *a);
bool profile_valid(const struct robot_profile *p, bool wifi);
bool avatar_read(struct avatar *a, const char *text, size_t n);
