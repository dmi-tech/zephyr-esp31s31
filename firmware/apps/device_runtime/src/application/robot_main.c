/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The application: demo cycle, Next button, "face" shell command and the talk
 * turns. It asks the screen for faces through the Display Service API
 * (display_service.h) and never touches LVGL, clips or the panel itself.
 */
#include <stdio.h>
#include <string.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/sys_io.h>
#include "display_service.h"
#include "face.h"
#include "anim.h"
#ifdef CONFIG_NETWORKING
/* dmis31-display-talk: the robot app's audio and talk link (stream/README.md) */
#include "hw.h"
#include "net_talk.h"
#include "emotion.h"
#include "robot_io.h"
#include "talk.h"
#include "audio_mgr.h"
#include "lesson_run.h"
static bool playing;
#endif

/* LP_SYSTEM_REG_SYS_CTRL_REG (apps/dmis31_robot): a system reset with
 * FORCE_DOWNLOAD_BOOT leaves the ROM ready for esptool ("dl").
 */
#define LP_SYS_CTRL_REG 0x20700008UL
#define LP_SYS_SW_RST BIT(1)
#define LP_FORCE_DOWNLOAD_BOOT BIT(2)

static int current = -1;
static bool demo;
static uint32_t deadline;
/* Commands from the shell: >= 0 a face (character * MOODS + mood), or one of
 * these; CHARACTER - c switches to character c.
 */
enum { DEMO = -2, NEXT = -3, BENCH = -4, CHARACTER = -10, BAD = -100 };
K_MSGQ_DEFINE(commands, sizeof(int), 8, 4);

#if DT_HAS_CHOSEN(zephyr_touch)
static void touch_log(struct input_event *event, void *user_data)
{
	static int x, y;
	static bool down;

	if (event->type == INPUT_EV_ABS && event->code == INPUT_ABS_X) {
		x = event->value;
	} else if (event->type == INPUT_EV_ABS && event->code == INPUT_ABS_Y) {
		y = event->value;
	} else if (event->type == INPUT_EV_KEY && event->code == INPUT_BTN_TOUCH) {
		if (!down && event->value) {
			printk("Touch: %d,%d\n", x, y);
		}
		down = event->value != 0;
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_CHOSEN(zephyr_touch)), touch_log, NULL);
#define TOUCH_READY device_is_ready(DEVICE_DT_GET(DT_CHOSEN(zephyr_touch)))
#else
#define TOUCH_READY 0	/* no touch panel chosen (qspi43.overlay) */
#endif


/* Intensity 70: the clip's own speed (anim.h). */
static void select_face_as(int id, unsigned intensity, unsigned transition_ms)
{
	disp_show(id, intensity, transition_ms);
	current = id;
	deadline = k_uptime_get_32() + 3000;
}

static void select_face(int id)
{
	select_face_as(id, ANIM_INTENSITY, 0);
}

#ifdef CONFIG_NETWORKING
/* The face of the talk link: listen, thinking, the reply's emotions as they
 * are heard. It only interrupts what the screen shows (as on branch dev_LCD:
 * the demo cycling every 3 s, or the face picked with Next or "face"), which
 * goes on where it was when the turn ends. "offline" shows only outside the
 * demo, so a missing server does not stop it.
 */
static bool update_talk(void)
{
	static int64_t last, gap;	/* longest pause of the drawing loop */
	static int before;		/* the face to go back to */
	static unsigned shown_intensity;
	int64_t now = k_uptime_get();
	struct emo_view v;

	net_talk_emotion(&v);	/* the Emotion Manager's choice (emotion.h) */
	int mood = v.emotion;

	/* a lesson runs without the server too */
	if ((demo || lesson_run_active()) && mood == talk_emotion_id("offline")) {
		mood = -1;
	}

	if (last && now - last > gap) {
		gap = now - last;
	}
	last = now;

	if (mood < 0 && !playing) {
		return false;
	}
	bool change = !playing || current != mood;

	if (!playing) {
		before = current < 0 ? 0 : current;
	}
	playing = mood >= 0;
	if (change) {
		/* the Animation Engine (anim.h): intensity -> clip speed,
		 * transition_ms -> cross-fade; back to the screen's face with a cut
		 */
		unsigned in = playing ? v.intensity : ANIM_INTENSITY;
		unsigned tr = playing ? v.transition_ms : 0;

		select_face_as(playing ? mood : before, in, tr);
		shown_intensity = in;
		net_talk_log("%s talk: %s at %lld ms (loop gap up to %lld ms), intensity %u, "
			     "%u ms a frame, transition %u ms\n",
			     disp_character_name(), playing ? moods[mood] : "end", now, gap, in,
			     disp_period_ms(), tr);
		gap = 0;
	} else if (playing && v.intensity != shown_intensity) {
		select_face_as(mood, v.intensity, 0);	/* same face, new speed */
		shown_intensity = v.intensity;
		net_talk_log("%s anim: %s intensity %u, %u ms a frame\n", disp_character_name(),
			     moods[mood],
			     v.intensity, disp_period_ms());
	}
	return true;
}

/*
 * Lip-sync (plan stage 4): the mouth follows the loudness of the reply being
 * heard (audio_mgr.h: one level per 40 ms window), pasted over the face.
 *
 * Measured per reply: for each mouth change, how long after its 40 ms window
 * began to be heard the new mouth was on the panel (all of it sent). Pass
 * mark of the plan: under 80 ms.
 */
#define LIP_GOAL_MS 80
#define LESSON_FADE_MS 300	/* lesson faces cross-fade (anim.h) */

static struct {
	int shown;		/* level on screen, -1: the clip's own mouth */
	unsigned changes, within, worst, sum;
} lip = {.shown = -1};

static void lip_update(void)
{
	int32_t heard;
	int m = net_talk_mouth(&heard);

	if (m == lip.shown) {
		return;
	}
	if (m < 0 && lip.changes) {
		net_talk_log("%s lip: %u mouth changes, shown %u ms after the sound on average, "
			     "worst %u ms, %u of %u within %u ms\n", disp_character_name(),
			     lip.changes,
			     lip.sum / lip.changes, lip.worst, lip.within, lip.changes,
			     LIP_GOAL_MS);
		lip.changes = lip.within = lip.worst = lip.sum = 0;
	}
	int32_t window_ms = heard / AMGR_WIN_MS * AMGR_WIN_MS;

	lip.shown = m;
	disp_mouth(m);	/* returns with the new mouth on the panel */
	if (m < 0 || net_talk_mouth(&heard) < 0) {
		return;	/* no reply (any more) */
	}
	unsigned late = heard > window_ms ? (unsigned)(heard - window_ms) : 0;

	lip.changes++;
	lip.sum += late;
	lip.worst = late > lip.worst ? late : lip.worst;
	lip.within += late < LIP_GOAL_MS;
}

static void on_button(int flags)
{
	/* hold the talk button (IO60) to speak to the server */
	if (flags & BTN_DOWN) {
		net_talk_press(true);
	}
	if (flags & BTN_UP) {
		net_talk_press(false);
	}
}
#endif

void face_next(void)
{
#ifdef CONFIG_NETWORKING
	if (playing) {
		return;
	}
#endif
	demo = false;
	select_face((current + 1) % DISP_MOODS);
}

/* Mầm & Mít (SWE2: the device picks the character). Also during a talk turn:
 * the face on screen goes on in the other character.
 */
static void set_character(int c)
{
	disp_set_character(c);
#ifdef CONFIG_NETWORKING
	net_talk_log("[face] character %s\n", disp_character_name());
#else
	printk("[face] character %s\n", disp_character_name());
#endif
}

void face_switch_character(void)
{
	set_character((disp_character() + 1) % DISP_CHARACTERS);
}

static int cmd_face(const struct shell *sh, size_t argc, char **argv)
{
	int id = BAD;

	if (argc == 2) {
		if (!strcmp(argv[1], "demo")) {
			id = DEMO;
		} else if (!strcmp(argv[1], "next")) {
			id = NEXT;
		} else if (!strcmp(argv[1], "bench")) {
			id = BENCH;
		} else if (!strcmp(argv[1], "character")) {
			shell_print(sh, "[face] character %s", disp_character_name());
			return 0;
		}
	} else if (!strcmp(argv[1], "character")) {
		for (int c = 0; c < DISP_CHARACTERS; c++) {
			if (!strcmp(argv[2], characters[c])) {
				id = CHARACTER - c;
			}
		}
	} else {
		for (int i = 0; i < DISP_CHARACTERS * DISP_MOODS; i++) {
			if (!strcmp(argv[1], characters[i / MOODS]) &&
			    !strcmp(argv[2], moods[i % MOODS])) {
				id = i;
				break;
			}
		}
	}
	if (id == BAD) {
		shell_error(sh, "face demo | next | bench | character [MIT|MAM] | MIT happy");
		return -EINVAL;
	}
	return k_msgq_put(&commands, &id, K_NO_WAIT);
}
SHELL_CMD_ARG_REGISTER(face, NULL, "demo | next | bench | character [MIT|MAM] | MIT mood",
		       cmd_face, 2, 1);


static int cmd_dl(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "[INFO] rebooting into download mode");
#ifdef CONFIG_NETWORKING
	hw_spk_amp(false);	/* before the codec loses its clock */
#endif
	k_msleep(50);
	(void)irq_lock();
	sys_write32(sys_read32(LP_SYS_CTRL_REG) | LP_FORCE_DOWNLOAD_BOOT, LP_SYS_CTRL_REG);
	sys_write32(sys_read32(LP_SYS_CTRL_REG) | LP_FORCE_DOWNLOAD_BOOT | LP_SYS_SW_RST,
		    LP_SYS_CTRL_REG);
	for (;;) {
	}
	return 0;
}
SHELL_CMD_ARG_REGISTER(dl, NULL, "Reboot into ROM download mode (for esptool)", cmd_dl, 1, 0);

static int cmd_reboot(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "[REBOOT]");
#ifdef CONFIG_NETWORKING
	hw_spk_amp(false);	/* before the codec loses its clock */
#endif
	k_msleep(50);
	sys_reboot(SYS_REBOOT_COLD);
	return 0;
}
SHELL_CMD_ARG_REGISTER(reboot, NULL, "Cold reboot", cmd_reboot, 1, 0);

int main(void)
{
	int err = disp_init();

	if (err) {
		return err;
	}
	current = disp_face();
	printk("%s; touch device ready: %d\n", disp_describe(), TOUCH_READY);
	demo = true;
	deadline = k_uptime_get_32() + 3000;
#ifdef CONFIG_NETWORKING
	for (int i = 0; i < MOODS; i++) {
		if (strcmp(moods[i], talk_emotion_names[i])) {
			printk("face.c and talk.c disagree on emotion %d\n", i);
		}
	}
	hw_init(on_button);
	net_talk_init();
	/* One 480x320 frame takes ~0.6 s of SPI at 4 MHz. Drawing at main's
	 * priority 0 kept the talk thread (4) from reading the microphone, so
	 * I2S overflowed and every turn sent 0 frames (2026-12-22). Draw below
	 * the audio, player and network threads (4..10) instead.
	 */
	k_thread_priority_set(k_current_get(), 11);
#endif
	for (;;) {
		int cmd;
		uint32_t now = k_uptime_get_32();

		bool streaming = false;
#ifdef CONFIG_NETWORKING
		streaming = update_talk();
		lip_update();
#endif
		/* a character switch is taken at once, even during a turn; the
		 * other commands wait for the turn to end
		 */
		if (!k_msgq_peek(&commands, &cmd) && cmd <= CHARACTER) {
			k_msgq_get(&commands, &cmd, K_NO_WAIT);
			set_character(CHARACTER - cmd);
		} else if (!streaming && !k_msgq_get(&commands, &cmd, K_NO_WAIT)) {
			if (cmd == BENCH) {
				disp_bench();
				continue;
			}
			demo = cmd == DEMO;
			if (cmd == NEXT) {
				face_next();
			} else if (demo) {
				select_face(0);
			} else {
				set_character(cmd / MOODS);
				select_face(cmd % MOODS);
			}
		}
#ifdef CONFIG_NETWORKING
		/* the Lesson Manager's face (lesson_face.h), when no talk turn is on;
		 * one asked for during a turn is drawn when the turn ends
		 */
		int lmood;
		unsigned lin;

		if (!streaming && lesson_run_face(&lmood, &lin)) {
			demo = false;
			select_face_as(lmood, lin, LESSON_FADE_MS);
			net_talk_log("%s lesson face: %s intensity %u\n", disp_character_name(),
				     moods[lmood], lin);
		}
#endif
		if (!streaming && demo && (int32_t)(now - deadline) >= 0) {
			select_face((current + 1) % DISP_MOODS);
		}
		disp_tick();
		k_sleep(K_MSEC(10));
	}
}
