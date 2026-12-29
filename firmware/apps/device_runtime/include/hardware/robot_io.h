/*
 * Small robot I/O logic, plain C shared with the PC harness:
 *
 *   button   talk button on IO60 (R-A06): debounce, press/release, short
 *            press, long press (back to the menu)
 *   leds     WS2812 effects for the robot's mood (plan F2): one frame of
 *            RGB per call, current-limited
 *   cues     short buzzer/speaker melodies (start, right, wrong, stars...)
 *   battery  1S Li-ion level from the fuel gauge (plan 2.7): normal / low /
 *            critical with hysteresis
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef DMIS31_ROBOT_IO_H
#define DMIS31_ROBOT_IO_H

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------- button */
#define BUTTON_DEBOUNCE_MS 30
#define BUTTON_LONG_MS 1500

enum {
	BTN_DOWN = 1,	/* debounced press */
	BTN_UP = 2,	/* debounced release */
	BTN_SHORT = 4,	/* released before BUTTON_LONG_MS */
	BTN_LONG = 8,	/* held BUTTON_LONG_MS (once per press) */
};

struct button {
	bool raw, stable;
	uint32_t raw_since, down_at;
	bool long_sent;
};

void button_init(struct button *b);
/* Feeds the raw level (true = pressed) at now_ms; returns BTN_* flags. Call
 * at least every 10 ms while the level changes, and on a timer while held.
 */
int button_feed(struct button *b, bool pressed, uint32_t now_ms);

/* ------------------------------------------------------------------ leds */
enum led_effect {
	LED_OFF,
	LED_IDLE,	/* slow teal breathing */
	LED_SCAN,	/* white camera light, blue chase */
	LED_LISTEN,	/* green, brightness follows the microphone level */
	LED_SPEAK,	/* warm yellow pulse */
	LED_THINK,	/* purple spinner while the model works */
	LED_HAPPY,	/* rainbow */
	LED_OOPS,	/* soft orange double blink */
	LED_LOW_BAT,	/* red blink */
	LED__N,
};

struct rgb8 {
	uint8_t r, g, b;
};

#define LED_MAX_SUM 1200	/* sum of all channels: ~ 1200/255*20 mA = 94 mA */

/* One frame of effect e at t_ms for n LEDs; level 0..100 for LED_LISTEN. */
void leds_render(enum led_effect e, uint32_t t_ms, int level, struct rgb8 *out, int n);
const char *led_effect_name(enum led_effect e);

/* ------------------------------------------------------------------ cues */
enum cue { CUE_BOOT, CUE_START, CUE_CARD, CUE_RIGHT, CUE_WRONG, CUE_STAR, CUE_LOW_BAT, CUE__N };

struct note {
	uint16_t hz;	/* 0 = rest */
	uint16_t ms;
};

/* Notes of a cue, terminated by {0, 0}. */
const struct note *cue_notes(enum cue c);
uint32_t cue_length_ms(enum cue c);
const char *cue_name(enum cue c);

/* --------------------------------------------------------------- battery */
#define BAT_LOW_PCT 15
#define BAT_CRITICAL_PCT 5
#define BAT_HYST_PCT 3

enum bat_state { BAT_UNKNOWN, BAT_NORMAL, BAT_LOW, BAT_CRITICAL };

struct battery {
	enum bat_state state;
	int pct;
	bool charging;
};

void battery_init(struct battery *b);
/* New reading; returns true when the state changed. While charging the
 * state is NORMAL whatever the level.
 */
bool battery_update(struct battery *b, int pct, bool charging);
const char *bat_state_name(enum bat_state s);

#endif
