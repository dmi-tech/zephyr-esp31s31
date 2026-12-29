/* SPDX-License-Identifier: Apache-2.0 */
/* Animation Engine: see anim.h. */
#include "anim.h"

#include <string.h>

unsigned anim_period_ms(unsigned intensity)
{
	if (intensity > 100) {
		intensity = 100;
	}
	return ANIM_PERIOD_MS * 170U / (100U + intensity);
}

void anim_init(struct anim *a)
{
	memset(a, 0, sizeof(*a));
	a->clip = -1;
}

static unsigned frame_at(const struct anim *a, uint32_t now_ms)
{
	return ((now_ms - a->start_ms) / a->period_ms) % ANIM_FRAMES;
}

void anim_play(struct anim *a, int clip, unsigned intensity, unsigned transition_ms,
	       uint32_t now_ms)
{
	unsigned period = anim_period_ms(intensity);

	if (clip == a->clip && a->period_ms) {
		/* same clip, new speed: stay on the frame being shown */
		unsigned f = frame_at(a, now_ms);

		a->period_ms = (uint16_t)period;
		a->start_ms = now_ms - f * period;
		a->intensity = (uint8_t)(intensity > 100 ? 100 : intensity);
		return;
	}
	a->blend_ms = a->clip >= 0 ? (uint16_t)transition_ms : 0;	/* nothing to fade from */
	a->clip = clip;
	a->intensity = (uint8_t)(intensity > 100 ? 100 : intensity);
	a->period_ms = (uint16_t)period;
	a->start_ms = now_ms;
	a->blend_start_ms = now_ms;
}

struct anim_pos anim_at(const struct anim *a, uint32_t now_ms)
{
	struct anim_pos p = {.clip = a->clip, .mix = ANIM_MIX_FULL};

	if (a->clip < 0 || !a->period_ms) {
		return p;
	}
	p.frame = frame_at(a, now_ms);
	if (a->blend_ms) {
		/* steps of ANIM_BLEND_STEP_MS, the first one right away, the new
		 * picture alone once blend_ms has passed
		 */
		unsigned steps = (a->blend_ms + ANIM_BLEND_STEP_MS - 1) / ANIM_BLEND_STEP_MS;
		uint32_t elapsed = now_ms - a->blend_start_ms;
		unsigned k = elapsed / ANIM_BLEND_STEP_MS + 1;

		if (elapsed < a->blend_ms) {
			p.mix = ANIM_MIX_FULL * (k > steps ? steps : k) / (steps + 1);
		}
	}
	p.blending = p.mix < ANIM_MIX_FULL;
	return p;
}

uint16_t anim_blend565(uint16_t from, uint16_t to, unsigned w)
{
	/* the three fields spread apart in 32 bits: g in 21..26, r 11..15, b 0..4 */
	uint32_t f = (from | (uint32_t)from << 16) & 0x07E0F81FU;
	uint32_t t = (to | (uint32_t)to << 16) & 0x07E0F81FU;
	uint32_t m;

	if (w >= ANIM_MIX_FULL) {
		return to;
	}
	m = ((f * (ANIM_MIX_FULL - w) + t * w) / ANIM_MIX_FULL) & 0x07E0F81FU;
	return (uint16_t)(m | m >> 16);
}
