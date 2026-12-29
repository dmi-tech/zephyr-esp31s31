/* Button, LED effects, cues, battery, see robot_io.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <string.h>

#include "robot_io.h"

/* ---------------------------------------------------------------- button */
void button_init(struct button *b)
{
	memset(b, 0, sizeof(*b));
}

int button_feed(struct button *b, bool pressed, uint32_t now_ms)
{
	int ev = 0;

	if (pressed != b->raw) {
		b->raw = pressed;
		b->raw_since = now_ms;
	}
	if (b->raw != b->stable && now_ms - b->raw_since >= BUTTON_DEBOUNCE_MS) {
		b->stable = b->raw;
		if (b->stable) {
			ev |= BTN_DOWN;
			b->down_at = b->raw_since;
			b->long_sent = false;
		} else {
			ev |= BTN_UP;
			if (!b->long_sent) {
				ev |= BTN_SHORT;
			}
		}
	}
	if (b->stable && !b->long_sent && now_ms - b->down_at >= BUTTON_LONG_MS) {
		b->long_sent = true;
		ev |= BTN_LONG;
	}
	return ev;
}

/* ------------------------------------------------------------------ leds */
static const char *const EFFECT_NAMES[LED__N] = {"off",   "idle",  "scan", "listen", "speak",
						 "think", "happy", "oops", "low_bat"};

const char *led_effect_name(enum led_effect e)
{
	return e < LED__N ? EFFECT_NAMES[e] : "?";
}

/* 0..255 triangle wave with period ms */
static int tri(uint32_t t, uint32_t period)
{
	uint32_t p = t % period;
	uint32_t h = period / 2;

	return (int)((p < h ? p : period - p) * 255 / h);
}

static struct rgb8 scale(struct rgb8 c, int k)	/* k 0..255 */
{
	return (struct rgb8){(uint8_t)(c.r * k / 255), (uint8_t)(c.g * k / 255),
			     (uint8_t)(c.b * k / 255)};
}

static struct rgb8 wheel(int pos)	/* 0..255 */
{
	pos &= 255;
	if (pos < 85) {
		return (struct rgb8){(uint8_t)(255 - pos * 3), (uint8_t)(pos * 3), 0};
	}
	if (pos < 170) {
		pos -= 85;
		return (struct rgb8){0, (uint8_t)(255 - pos * 3), (uint8_t)(pos * 3)};
	}
	pos -= 170;
	return (struct rgb8){(uint8_t)(pos * 3), 0, (uint8_t)(255 - pos * 3)};
}

void leds_render(enum led_effect e, uint32_t t, int level, struct rgb8 *out, int n)
{
	static const struct rgb8 teal = {0, 160, 150}, white = {200, 200, 200}, blue = {0, 60, 255},
				 green = {40, 220, 60}, yellow = {255, 170, 20},
				 purple = {150, 40, 220}, orange = {255, 90, 0}, red = {255, 0, 0};

	for (int i = 0; i < n; i++) {
		struct rgb8 c = {0, 0, 0};

		switch (e) {
		case LED_IDLE:
			c = scale(teal, 20 + tri(t, 4000) * 100 / 255);
			break;
		case LED_SCAN:
			/* LED 0 lights the card; the others chase */
			c = i == 0 ? white
				   : scale(blue, (int)((t / 120 + (uint32_t)i) % (uint32_t)(n > 1 ? n - 1 : 1)) ==
							   0
						   ? 200
						   : 20);
			break;
		case LED_LISTEN:
			c = scale(green, 30 + (level < 0 ? 0 : level > 100 ? 100 : level) * 225 / 100);
			break;
		case LED_SPEAK:
			c = scale(yellow, 60 + tri(t, 600) * 150 / 255);
			break;
		case LED_THINK: {
			int head = (int)(t / 100 % (uint32_t)n);
			int d = (i - head + n) % n;

			c = scale(purple, d == 0 ? 220 : d == n - 1 ? 80 : 10);
			break;
		}
		case LED_HAPPY:
			c = wheel((int)(t / 4) + i * 256 / (n > 0 ? n : 1));
			break;
		case LED_OOPS:
			c = (t % 1000 < 150 || (t % 1000 >= 300 && t % 1000 < 450)) ? scale(orange, 180)
										    : c;
			break;
		case LED_LOW_BAT:
			c = t % 2000 < 200 ? scale(red, 150) : c;
			break;
		default:
			break;
		}
		out[i] = c;
	}
	/* current limit: scale everything down if the sum is too high */
	int sum = 0;

	for (int i = 0; i < n; i++) {
		sum += out[i].r + out[i].g + out[i].b;
	}
	if (sum > LED_MAX_SUM) {
		for (int i = 0; i < n; i++) {
			out[i] = scale(out[i], LED_MAX_SUM * 255 / sum);
		}
	}
}

/* ------------------------------------------------------------------ cues */
#define C5 523
#define D5 587
#define E5 659
#define G5 784
#define A5 880
#define C6 1047
#define E6 1319
#define G4 392
#define E4 330

static const struct note n_boot[] = {{C5, 90}, {E5, 90}, {G5, 90}, {C6, 160}, {0, 0}};
static const struct note n_start[] = {{G5, 80}, {C6, 120}, {0, 0}};
static const struct note n_card[] = {{E6, 60}, {0, 0}};
static const struct note n_right[] = {{C5, 90}, {E5, 90}, {G5, 90}, {C6, 200}, {0, 0}};
static const struct note n_wrong[] = {{G4, 150}, {0, 40}, {E4, 250}, {0, 0}};
static const struct note n_star[] = {{A5, 70}, {E6, 110}, {0, 0}};
static const struct note n_low[] = {{E5, 120}, {0, 80}, {E5, 120}, {0, 80}, {C5, 300}, {0, 0}};
static const struct note *const CUES[CUE__N] = {n_boot,  n_start, n_card, n_right,
						n_wrong, n_star,  n_low};
static const char *const CUE_NAMES[CUE__N] = {"boot", "start", "card", "right",
					      "wrong", "star", "low_bat"};

const struct note *cue_notes(enum cue c)
{
	return c < CUE__N ? CUES[c] : n_card;
}

uint32_t cue_length_ms(enum cue c)
{
	uint32_t ms = 0;

	for (const struct note *n = cue_notes(c); n->ms; n++) {
		ms += n->ms;
	}
	return ms;
}

const char *cue_name(enum cue c)
{
	return c < CUE__N ? CUE_NAMES[c] : "?";
}

/* --------------------------------------------------------------- battery */
static const char *const BAT_NAMES[] = {"unknown", "normal", "low", "critical"};

void battery_init(struct battery *b)
{
	memset(b, 0, sizeof(*b));
	b->pct = -1;
}

bool battery_update(struct battery *b, int pct, bool charging)
{
	enum bat_state s = b->state;

	b->pct = pct;
	b->charging = charging;
	if (charging) {
		s = BAT_NORMAL;
	} else if (s == BAT_UNKNOWN || s == BAT_NORMAL) {
		s = pct <= BAT_CRITICAL_PCT ? BAT_CRITICAL : pct <= BAT_LOW_PCT ? BAT_LOW : BAT_NORMAL;
	} else if (s == BAT_LOW) {
		s = pct <= BAT_CRITICAL_PCT ? BAT_CRITICAL
		    : pct > BAT_LOW_PCT + BAT_HYST_PCT ? BAT_NORMAL
						       : BAT_LOW;
	} else {	/* critical: only charging or a clear rise leaves it */
		s = pct > BAT_CRITICAL_PCT + BAT_HYST_PCT ? (pct > BAT_LOW_PCT ? BAT_NORMAL : BAT_LOW)
							  : BAT_CRITICAL;
	}
	bool changed = s != b->state;

	b->state = s;
	return changed;
}

const char *bat_state_name(enum bat_state s)
{
	return s <= BAT_CRITICAL ? BAT_NAMES[s] : "?";
}
