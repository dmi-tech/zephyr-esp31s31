/*
 * Learning progress on the SD card (R-U03): stars and, per card word, how
 * often it was seen and said or shown correctly.
 *
 * File "progress.bin", little-endian:
 *   "RPG1", u32 entries, u32 stars, u32 saves
 *   entries x { char word[16], u16 seen, u16 correct }
 *   u32 CRC-32 of everything before it
 * Entries are keyed by the word, not by its index, so editing
 * lessons/themes.txt keeps the progress of the words that stay. Words with
 * nothing recorded are not written.
 *
 * Plain C, shared with the PC harness.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_PROGRESS_H
#define DMIS31_ROBOT_PROGRESS_H

#include <stddef.h>
#include <stdint.h>

#include "lesson.h"

#define PROGRESS_WORD_MAX 16
#define PROGRESS_MAX_BYTES (16 + LESSON_MAX_THEMES * 20 + 4)

uint32_t progress_crc32(const void *data, size_t n);

/* Serialises l; word(i) names theme i. Returns the size written, or -1 if
 * max is too small. *saves is stored and then incremented.
 */
int progress_save(const struct lesson *l, const char *(*word)(int i), uint32_t *saves,
		  uint8_t *buf, size_t max);
/* Applies a saved file to l (progress fields only); words no longer in the
 * card list are skipped. Returns how many words were restored, or
 * -1 bad magic/size, -2 bad CRC.
 */
int progress_load(struct lesson *l, int (*find)(const char *word), uint32_t *saves,
		  const uint8_t *buf, size_t len);

#endif
