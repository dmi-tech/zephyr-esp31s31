/*
 * The face of the Lesson Manager (plan stage 6): which emotion and intensity
 * the character shows for an action of lesson.h. Mầm & Mít show the lesson
 * the way they show a talk reply: through the Emotion names of talk.h, so the
 * same clips, Animation Engine and character choice serve both.
 *
 *   show_menu         idle      70   back to the menu
 *   camera_on         excited   60   waiting for a card
 *   say_word, ask_word, story_start
 *                     speaking  70   (show_card comes with one of these
 *                                    in the same batch: no face of its own)
 *   listen_start      listen    70   the child's turn to speak
 *   feedback 3 stars  cheer    100
 *            2 stars  happy     80
 *            1 star   happy     50
 *            0 stars  sad       40   gentle: "Let's try again!"
 *   anything else     no change (emotion NULL)
 *
 * One face per batch of actions (lesson_handle()): the last one with a face.
 *
 * Portable (no Zephyr headers); tested by the robot selftest (LESSON-FACE).
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_LESSON_FACE_H
#define DMIS31_ROBOT_LESSON_FACE_H

#include <stdint.h>
#include "lesson.h"

struct lesson_face {
	const char *emotion;	/* a talk.h emotion name, or NULL: keep the face */
	uint8_t intensity;	/* 0..100 */
};

struct lesson_face lesson_face_of(const struct lesson_action *a);

#endif
