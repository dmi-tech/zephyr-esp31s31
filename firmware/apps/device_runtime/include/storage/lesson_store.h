/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include "progress.h"

struct lesson_store {
    uint8_t buf[PROGRESS_MAX_BYTES + 1]; /* detect a valid prefix with an extra tail */
    uint32_t saves;
    bool writable;
};

/* Read primary, temp, backup in that order. Recovered copies and damaged
 * sets are read-only to avoid truncating the last healthy file on power loss. */
int lesson_restore(struct lesson_store *store, struct lesson *book,
                   int (*find)(const char *),
                   int (*read)(const char *, uint32_t, void *, size_t),
                   int (*write)(const char *, const void *, size_t));
int lesson_commit(struct lesson_store *store, const struct lesson *book,
                  const char *(*word)(int),
                  int (*write)(const char *, const void *, size_t));
