/*
 * Card reader of the robot (plan 2.2, R-C05): grey frame in, card out.
 *
 * Every flashcard carries a QR code:
 *   W:<word>     a theme word of lessons/themes.txt   -> EV_CARD
 *   M:<mode>     story | cards | repeat | quiz        -> EV_MODE
 *   M:menu       back to the menu                     -> EV_MENU
 * quirc (third_party/quirc, ISC) finds and decodes the codes. The tracker
 * reports a card once it was read in two frames no more than VISION_HOLD_MS
 * apart (a frame in between may miss it), and the same card again only after
 * it was not read for VISION_GONE_MS.
 *
 * Frames come from the camera as YUYV or RGB565; the helpers below turn them
 * into the 8-bit grey image quirc reads, optionally at half size.
 *
 * Plain C, shared with the PC harness.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_VISION_H
#define DMIS31_ROBOT_VISION_H

#include <stdbool.h>
#include <stdint.h>

enum vision_kind { VK_NONE, VK_WORD, VK_MODE, VK_MENU, VK_UNKNOWN };

#define VISION_TEXT_MAX 32
#define VISION_GONE_MS 1500	/* away this long: the same card counts again */
#define VISION_STABLE_FRAMES 2	/* reads of the same card ... */
#define VISION_HOLD_MS 400	/* ... with gaps no longer than this */

struct vision_card {
	enum vision_kind kind;
	int index;	/* VK_WORD: theme index; VK_MODE: 0 story, 1 cards, 2 repeat, 3 quiz */
	char text[VISION_TEXT_MAX];	/* payload as read */
};

struct vision_stats {
	int grids;	/* QR candidates found */
	int decoded;	/* of those, decoded */
	int zoomed;	/* of those, decoded only on the zoomed retry */
	int errors;	/* failed decodes (last error in err) */
	int err;
};

#define VISION_ZOOM 2	/* second try on a failed code: its area at 2x */
#define VISION_ZOOM_MAX 320	/* side of the zoomed image */

struct vision {
	struct quirc *q;
	struct quirc *qz;	/* zoomed retry */
	uint8_t *gray;		/* the frame; quirc thresholds its own copy */
	int w, h;
	int (*find_word)(const char *word);	/* theme index or -1 */
	struct vision_stats st;
};

/* Returns 0, or -1 when out of memory. */
int vision_init(struct vision *v, int w, int h, int (*find_word)(const char *word));
void vision_free(struct vision *v);

/* The w x h grey buffer to fill before vision_decode(). */
uint8_t *vision_image(struct vision *v);
/* Decodes the codes in the image. Writes up to max cards (unknown payloads
 * as VK_UNKNOWN); returns how many were found.
 */
/* Needs about 10 KB of stack (quirc_decode() alone 9.3 KB). */
int vision_decode(struct vision *v, struct vision_card *out, int max);

/* Payload -> card. */
void vision_parse(const char *payload, int len, int (*find_word)(const char *word),
		  struct vision_card *out);

/* Frame converters. scale 1 = same size, 2 = half (2x2 average). dst is
 * (w/scale) x (h/scale).
 */
void vision_gray_from_yuyv(uint8_t *dst, const uint8_t *src, int w, int h, int scale);
void vision_gray_from_rgb565(uint8_t *dst, const uint16_t *src, int w, int h, int scale,
			     bool swap);

struct vision_track {
	struct vision_card seen;	/* candidate */
	int count;
	uint32_t seen_ms;		/* last read of the candidate */
	struct vision_card reported;	/* last card reported */
	uint32_t last_seen_ms;		/* of the reported card */
	bool have_reported;
};

void vision_track_init(struct vision_track *t);
/* The camera starts again after a pause: a card reported before counts as
 * still in view until it has been missing for VISION_GONE_MS from now.
 */
void vision_track_resume(struct vision_track *t, uint32_t now_ms);
/* Feeds the result of one frame (card NULL when none was read). Returns true
 * when the card should be reported now; it is then copied to *out.
 */
bool vision_track_feed(struct vision_track *t, const struct vision_card *card, uint32_t now_ms,
		       struct vision_card *out);

#endif
