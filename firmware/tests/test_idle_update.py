"""Run the real S31 muted session scheduler against deterministic host boundaries."""
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class IdleUpdate(unittest.TestCase):
    def test_release_gesture_without_wake_or_accidental_update(self):
        src = (ROOT / "apps/device_runtime/src/application/companion_main.c").read_text()
        button = src[src.index("static void board_button("):src.index("void companion_lesson(void)")]
        test = r"""
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#define IS_ENABLED(c) 0
#define COUNT(c) ((void)0)
#define CONFIG_BOOTLOADER_MCUBOOT 1
#define CONFIG_DMIS31_AUTO_UPDATE 1
#define CONFIG_DMIS31_LESSON_HOLD_MS 2700
#define CONFIG_DMIS31_EXTENDED_HOLD_MS 5600
enum { BTN_DOWN=1, BTN_UP=2, BTN_LONG=4, BTN_SHORT=8, MUTED, WAKE_ONLY, CONVERSATION };
static int mode=MUTED, current, provisioned=1, update_now, run, calls, lessons;
static uint32_t now;
#define k_uptime_get_32() now
#define atomic_get(x) (*(x))
#define atomic_set(x,v) (*(x)=(v))
#define k_sem_give(x) (++*(x))
static void companion_button(int flags) { ++calls; }
static void companion_lesson(void) { ++lessons; }
""" + button + r"""
static void press(unsigned duration) {
    board_button(BTN_DOWN);
    now += duration;
    board_button(BTN_LONG);
    assert(!run);
    board_button(BTN_UP);
}
int main(void) {
    press(CONFIG_DMIS31_LESSON_HOLD_MS - 1);
    assert(calls == 1 && !run);
    press(CONFIG_DMIS31_EXTENDED_HOLD_MS - 1);
    assert(lessons == 1 && !run);
    current = 1;
    press(CONFIG_DMIS31_EXTENDED_HOLD_MS);
    current = provisioned = 0;
    press(CONFIG_DMIS31_EXTENDED_HOLD_MS);
    assert(!update_now && calls == 1 && !run);
    provisioned = 1;
    mode = CONVERSATION;
    press(CONFIG_DMIS31_EXTENDED_HOLD_MS);
    assert(calls == 2 && !update_now && !run);
    now = UINT32_MAX - 12;
    mode = MUTED;
    press(CONFIG_DMIS31_EXTENDED_HOLD_MS);
    assert(run == 1 && update_now && mode == MUTED && calls == 2 && lessons == 1);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            self.compile_and_run(test, [], Path(tmp) / "button")

    def test_signed_trial_and_idle_poll(self):
        main = (ROOT / "apps/device_runtime/src/application/companion_main.c").read_text()
        start = main.index("static void confirm_dialogue(void)")
        scheduler = main[start:main.rindex("\n#endif", start, main.index("static void session_task(", start))]
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define K_MSEC(x) (x)
#define MSEC_PER_SEC 1000
#define CONFIG_DMIS31_UPDATE_IDLE_S 11
#define CONFIG_DMIS31_UPDATE_POLL_S 72
#define CONFIG_DMIS31_AUDIO_CHECK_RETRY_POLL_S 60
#define CONFIG_DMIS31_CONTROL_POLL_MS 2
#define CONFIG_DMIS31_HANDSHAKE_MS 1500
#define DMI_VOICE_HEADER 32
#define DMI_VOICE_HELLO 1
#define DMI_VOICE_OK 0
#define SYS_REBOOT_COLD 1
enum { MUTED, UPDATE, CONVERSATION };
static int mode, update_stop, update_now, current, run;
static int online, audio, confirmed, opened, waiting, grant, packet, kind, closed;
static int held, action, rebooted, ready, calls, provisioned = 1;
static int64_t now, waited;
struct avatar { int idle; };
static struct {
    struct { struct avatar face; char token[65]; } profile;
    struct avatar avatar;
    struct { int epoch; } session;
    uint8_t rx[64];
} d;
static bool link_online(void) {return online;}
static bool hw_audio_out(void) {return audio;}
static bool boot_is_img_confirmed(void) {return confirmed;}
static int atomic_get(int *n) {return *n;}
static void atomic_clear(int *n) {*n = 0;}
static void atomic_set(int *n, int v) {*n = v;}
static bool atomic_cas(int *n, int v, int w) {
    if (*n != v) return false;
    *n = w;
    return true;
}
static int link_open(void *p, void *s, struct avatar *a) {opened++; return waiting;}
static void link_close(void) {closed++;}
static int link_wait(uint8_t *rx, int ms) {
    assert(ms == CONFIG_DMIS31_HANDSHAKE_MS);
    rx[3] = kind;
    return packet;
}
static int dmi_voice_receive(void *s, uint8_t *r, int n) {
    d.session.epoch = grant;
    if (action) mode = CONVERSATION;
    return grant < 0 ? -1 : 0;
}
static void dmi_voice_offline(void *s) {d.session.epoch = 0;}
static int confirm_error;
static int boot_write_img_confirmed(void) {
    if (confirm_error) return -1;
    ++confirmed;
    return 0;
}
#ifdef CONFIG_DMIS31_AUDIO_CHECK
static int audio_result, permitted, activated;
static bool retry;
static bool check_audio_needs_update(void) {return retry;}
static const char *audio_stage;
static bool check_audio_arm(const char *token) {
    assert(token == d.profile.token && confirmed && d.session.epoch && !held && mode == MUTED);
    return permitted;
}
static void check_audio_finish(const char *stage, int error, bool cancelled) {assert(false);}
static void k_sem_give(int *s) {assert(s==&run && mode==CONVERSATION); ++activated;}
#endif
static int64_t k_uptime_get(void) {return now;}
static int k_sem_take(int *s, int64_t ms) {
    waited = ms;
    if (action) return 0;
    now += ms;
    return -1;
}
static int hw_button_down(void) {return held;}
static int dmis31_update(void *p, int *stop) {
    assert(!*stop && mode == UPDATE && current && online && confirmed);
    ++calls;
    now += 123;
    return ready;
}
static void k_msleep(int ms) {assert(false);}
static void sys_reboot(int type) {assert(type == SYS_REBOOT_COLD); ++rebooted;}
""" + scheduler + r"""
int main(void) {
    assert(idle_update() && !opened && !calls);
    online = 1;
    confirm_dialogue();
    assert(!opened);
    audio = 1;
    confirm_dialogue();
    assert(opened == 1 && !closed);
    waiting = 1;
    packet = DMI_VOICE_HEADER - 1;
    kind = DMI_VOICE_HELLO;
    grant = 1;
    confirm_dialogue();
    packet++;
    kind++;
    confirm_dialogue();
    kind--;
    grant = -1;
    confirm_dialogue();
    grant = 0;
    confirm_dialogue();
    grant = action = 1;
    confirm_dialogue();
    assert(!confirmed && !d.session.epoch && !d.rx[3] && closed == 5);
    mode = MUTED;
    assert(!idle_update() && !calls);
    action = 0;
    confirm_error = 1;
    confirm_dialogue();
    assert(!confirmed && mode == MUTED);
    confirm_error = 0;
    assert(idle_update() && confirmed == 1 && closed == 7 && !calls);
    held = 1;
    assert(idle_update() && !calls);
    held = 0;
    mode = CONVERSATION;
    assert(idle_update() && !calls);
    mode = MUTED;
    assert(idle_update() && calls == 1 && !current && mode == MUTED && !rebooted);
    assert(waited == CONFIG_DMIS31_UPDATE_IDLE_S * MSEC_PER_SEC);
    action = 1;
    assert(!idle_update() && calls == 1);
    assert(waited == CONFIG_DMIS31_UPDATE_POLL_S * MSEC_PER_SEC);
    now += waited;
    action = 0;
    ready = 1;
    assert(idle_update() && calls == 2 && rebooted == 1);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    assert(!activated);
    permitted = 1;
    confirm_dialogue();
    assert(!activated); /* ordinary confirmed boot */
    held = 1;
    confirmed = 0;
    confirm_dialogue();
    assert(!activated);
    held = 0;
    confirmed = 0;
    d.profile.face.idle = 6;
    int before = closed;
    confirm_dialogue();
    assert(activated == 1 && confirmed && mode == CONVERSATION);
    assert(closed == before && d.session.epoch && d.avatar.idle == 6);
    link_close();
    dmi_voice_offline(&d.session);
    mode = MUTED;
    confirm_dialogue();
    assert(activated == 1);
    ready = 0;
    retry = true;
    assert(idle_update() && calls == 3);
    action = 1;
    assert(!idle_update() && waited == CONFIG_DMIS31_AUDIO_CHECK_RETRY_POLL_S * MSEC_PER_SEC);
    action = 0;
    now += waited;
    retry = false;
    assert(idle_update());
#endif
    assert(waited == CONFIG_DMIS31_UPDATE_IDLE_S * MSEC_PER_SEC);
    /* A local update request wakes the poller even during a long wait.
     * A concurrent session consumes the request without starting a pull. */
    int previous = calls;
    int64_t triggered = now;
    ready = 0;
    action = update_now = 1;
    assert(idle_update() && calls == previous + 1 && !update_now && mode == MUTED);
    assert(now == triggered + 123 && !current);
    assert(!idle_update() && calls == previous + 1);
    mode = CONVERSATION;
    update_now = 1;
    assert(!idle_update() && mode == CONVERSATION && !update_now && calls == previous + 1);
    mode = MUTED;
    online = 0;
    update_now = 1;
    assert(idle_update() && !update_now && calls == previous + 1);
}
"""
        with tempfile.TemporaryDirectory() as folder:
            for config in ([], ["-DCONFIG_DMIS31_AUDIO_CHECK=1"]):
                self.compile_and_run(code, config, Path(folder) / "idle")

    @staticmethod
    def compile_and_run(code, config, exe):
        subprocess.run(["cc", *config, "-std=c11", "-Wall", "-Werror", "-fsanitize=undefined",
                        "-fno-sanitize-recover=all", "-x", "c", "-", "-o", exe],
                       input=code, text=True, check=True)
        subprocess.run([exe], check=True)
