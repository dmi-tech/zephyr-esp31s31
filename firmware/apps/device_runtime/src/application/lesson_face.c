/* The face of the Lesson Manager. See lesson_face.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "lesson_face.h"

#include <stddef.h>

struct lesson_face lesson_face_of(const struct lesson_action *a)
{
	static const struct lesson_face stars[4] = {
		{"sad", 40}, {"happy", 50}, {"happy", 80}, {"cheer", 100},
	};
	struct lesson_face f = {NULL, 0};

	switch (a->act) {
	case ACT_SHOW_MENU:
		f = (struct lesson_face){"idle", 70};
		break;
	case ACT_CAMERA_ON:
		f = (struct lesson_face){"excited", 60};
		break;
	case ACT_SAY_WORD:
	case ACT_ASK_WORD:
	case ACT_STORY_START:
		f = (struct lesson_face){"speaking", 70};
		break;
	case ACT_LISTEN_START:
		f = (struct lesson_face){"listen", 70};
		break;
	case ACT_FEEDBACK:
		f = stars[a->arg < 0 ? 0 : a->arg > 3 ? 3 : a->arg];
		break;
	default:
		break;
	}
	return f;
}
