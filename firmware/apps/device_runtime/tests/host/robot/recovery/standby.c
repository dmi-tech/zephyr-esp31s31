/* SPDX-License-Identifier: Apache-2.0 */
/* Host peripherals only. The scheduler, profile loader, TLS client,
 * protocol parser, flash writer and MCUboot APIs run unchanged. */
#define _GNU_SOURCE
#include <time.h>
#include <stdlib.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/sys/reboot.h>
#include <nsi_main.h>
#include "voice_link.h"
#include "dmi_codec.h"
#include "hw.h"
#include "companion_ui.h"
#include "practice.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_ARCH_POSIX) && IS_ENABLED(CONFIG_DMIS31_AUTO_UPDATE));
BUILD_ASSERT(IS_ENABLED(CONFIG_DMIS31_TURN_AUDIO) && IS_ENABLED(CONFIG_DMIS31_LINK_CHECK));
BUILD_ASSERT(DT_PROP(DT_PATH(zephyr_user), dmi_boot_talk));

static bool trial, cue;
static int64_t started;

const char *access_start(void)
{
    const struct device *rtc = DEVICE_DT_GET(DT_ALIAS(rtc));
    const char *value = getenv("SIM_TIME");
    time_t seed = value ? strtoll(value, NULL, 10) : 0;
    /* glibc struct tm can be larger than struct rtc_time. */
    struct tm utc;
    if (!seed || !gmtime_r(&seed, &utc)) nsi_exit(2);
    struct rtc_time now = {
        .tm_year = utc.tm_year, .tm_mon = utc.tm_mon, .tm_mday = utc.tm_mday,
        .tm_hour = utc.tm_hour, .tm_min = utc.tm_min, .tm_sec = utc.tm_sec,
        .tm_wday = utc.tm_wday,
    };
    if (rtc_set_time(rtc, &now)) nsi_exit(3);
    return NULL;
}

bool access_carrier(void) { return true; }
bool link_online(void) { return true; }
const char *link_wait_status(void) { nsi_exit(4); }

void hw_init(void (*button)(int))
{
    /* Do not send an input event, even on the trial boot. */
    trial = !boot_is_img_confirmed();
    started = k_uptime_get();
}

bool hw_audio_out(void) { return cue; }
bool hw_button_down(void) { return false; }
void hw_volume(int percent) {}

int hw_tone(int hz, int ms)
{
    if (cue || hz != CONFIG_DMIS31_BOOT_TONE_HZ || ms != CONFIG_DMIS31_BOOT_TONE_MS)
        nsi_exit(5);
    cue = true;
    return 0;
}

/* Only HELLO and the firmware stream are permitted during these boots. */
bool dmi_codec_start(void) { return trial && cue; }
void dmi_codec_stop(void) {}
bool dmi_decode(const uint8_t *p, size_t n, uint8_t *pcm) { nsi_exit(6); }
int dmi_encode(const uint8_t *pcm, uint8_t *p) { nsi_exit(6); }
void hw_level_speech(int16_t *pcm, size_t count) { nsi_exit(6); }
int hw_mic_stream(int ms, int (*sink)(void *, const int16_t *, int), void *ctx,
                  const atomic_t *stop, const char **stage) { nsi_exit(6); }
int hw_spk_stream(int (*src)(void *, int16_t *, int), void *ctx, const atomic_t *stop,
                  struct hw_say_stats *st, void (*retired)(unsigned)) { nsi_exit(6); }
void practice_locale(unsigned language) {}
bool practice_input(bool confirm) { nsi_exit(7); }
void practice_prepare(void) { nsi_exit(7); }
void practice_run(void) { nsi_exit(7); }
void practice_stop(void) {}
void ui_caption(enum caption_action action) {}
int ui_init(const struct robot_profile *p) { return 0; }
void ui_state(dmi_face_state_t state, unsigned mood) {}
void ui_notice(const char *text) { if (text) printk("STAGE %s\n", text); }
void ui_speech(const struct speech_cue *cue, unsigned remaining, const uint8_t *meta,
               uint8_t level, unsigned mood) { nsi_exit(8); }
void ui_avatar(const struct avatar *face, const uint8_t *ix) {}
void ui_clear(void) {}
void ui_pcm(const uint8_t *meta, uint8_t level) { nsi_exit(8); }

void ui_sync(void)
{
    if (trial && boot_is_img_confirmed()) {
        printk("SIM confirmed\n");
        nsi_exit(0);
    }
}

/* End this process at reset. The parent starts MCUboot over the same flash. */
FUNC_NORETURN void standby_reboot(int type)
{
    int64_t elapsed = k_uptime_get() - started;
    if (type != SYS_REBOOT_COLD || !cue) nsi_exit(9);
    /* The server responds unchanged once before offering a release. */
    int64_t retry = MAX(CONFIG_DMIS31_UPDATE_IDLE_S, CONFIG_DMIS31_UPDATE_POLL_S);
    if (!trial && mcuboot_swap_type() == BOOT_SWAP_TYPE_TEST &&
        elapsed >= (CONFIG_DMIS31_UPDATE_IDLE_S + retry) * MSEC_PER_SEC)
        printk("SIM automatic\n");
    else if (trial && !boot_is_img_confirmed() && elapsed >= CONFIG_DMIS31_TRIAL_TIMEOUT_MS)
        printk("SIM unconfirmed\n");
    else
        nsi_exit(10);
    nsi_exit(0);
}
