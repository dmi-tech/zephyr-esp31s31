/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Lesson Manager in dmis31-display-talk (lesson_run.c): shell command
 * "lesson", threads started at boot.
 */
#ifndef DMIS31_LESSON_RUN_H
#define DMIS31_LESSON_RUN_H

#include <stdbool.h>

/* A new face asked for by the lesson since the last call: true and the mood
 * (talk.h emotion id) and intensity. For the drawing loop.
 */
bool lesson_run_face(int *mood, unsigned *intensity);
/* A lesson is running (not at the menu). */
bool lesson_run_active(void);

#endif
