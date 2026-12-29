/*
 * Copyright (c) 2026 DMI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OTAFLEET_ESP32S3_JSON_MEMBER_H_
#define OTAFLEET_ESP32S3_JSON_MEMBER_H_

#include <stddef.h>

/*
 * Extract exactly one top-level object-valued JSON member without decoding its
 * contents.  The returned range remains within json and is not NUL-terminated.
 */
int otafleet_json_extract_top_level_object_member(const char *json, size_t json_length,
						  const char *member, const char **object,
						  size_t *object_length);

#endif
