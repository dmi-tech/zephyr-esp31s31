/* SPDX-License-Identifier: Apache-2.0 */
/* Exercise the real companion, audio queues, endpoint detector and LVGL.
 * Only the button, codec, storage and decoded wire peer are local fixtures. */
#include <zephyr/sys/byteorder.h>
#include <stdlib.h>
#include <string.h>
#include "companion_ui.h"
#include "hw.h"
#include "speaker_clock.h"
#include "voice_link.h"
#include "panel.h"
#include "bridge.h"
#include "lcd_style.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_DMIS31_TURN_AUDIO) && !IS_ENABLED(CONFIG_NETWORKING));
BUILD_ASSERT(DT_PROP(DT_PATH(zephyr_user), dmi_boot_talk) == 1);

/* The speaker must be able to start before the midpoint pause. */
enum { REPLY_FRAMES = MAX(32, 2 * CONFIG_DMIS31_PLAYBACK_PREROLL),
       BLOCK = DMI_VOICE_SAMPLES / 2 };
static const char *const questions[] = {"Hai cộng hai bằng mấy?", "Ba cộng ba bằng mấy?"};
static const char *const replies[] = {"Hai cộng hai bằng bốn.", "Ba cộng ba bằng sáu."};
static const char *scenario;
static K_SEM_DEFINE(boot_finished, 0, 1);
static void (*button)(int);
static enum led_effect led;
static unsigned opens, closes, starts, answers, drains, tones, boot_tones, packets, played;
static unsigned mic_blocks, sent, part, utterance, turn, seq, goal;
static uint32_t ready, lost, ended, last_play, max_delay;
static bool live, rx, tx, stop, saw_loss, muted_cc, bridge;
static unsigned gaps, resumes;
static uint32_t gap_stamp, max_clear;
static uint8_t sid[16];
static bool test(const char *s) { return !strcmp(scenario, s); }
static unsigned item(void) { return (starts - 1) % ARRAY_SIZE(replies); }
static unsigned reply_frames(void) { return test("brief") ? 2 : REPLY_FRAMES; }

void hw_init(void (*cb)(int))
{
    scenario = getenv("SIM_SCENARIO");
    REQUIRE(scenario);
    button = cb;
    bridge = test("speech");
    muted_cc = test("no_subtitles");
    goal = test("repeat") ? 100 : test("slow") ? 24 : 2;
}

void hw_leds(enum led_effect effect) { led = effect; }
int hw_tone(int hz, int ms)
{
    REQUIRE(!rx && !tx);
    if (hz == 440) {
        REQUIRE(!live && !tones && !boot_tones);
        ++boot_tones;
        panel_boot();
    } else {
        REQUIRE(hz == 880 && live && opens == tones + 1);
        ++tones;
    }
    k_msleep(ms);
    if (hz == 440) k_sem_give(&boot_finished);
    return 0;
}

void hw_volume(int percent) {}
bool hw_sd_ready(void) { return false; }
int hw_file_load(const char *path, void *dst, size_t size, bool (*valid)(const void *, size_t))
{
    return -ENOENT;
}
int hw_file_save(const char *path, const void *data, size_t size) { return -ENODEV; }
int hw_file_part(const char *path, uint32_t off, void *dst, size_t size) { return -ENOENT; }
bool hw_audio_out(void) { return true; }
const struct vpk *hw_voice(void) { return NULL; }
bool tts_covers(const struct vpk *v, const char *s) { return false; }
uint32_t tts_length_ms(const struct vpk *v, const char *s) { return 0; }
int hw_say(const char *s, void (*cb)(int), const atomic_t *cancel, struct hw_say_stats *stats)
{
    return -ENOTSUP;
}
int hw_listen(int ms, struct vad *v, const atomic_t *cancel) { return -ENOTSUP; }

int hw_mic_stream(int max_ms, int (*sink)(void *, const int16_t *, int), void *ctx,
                  const atomic_t *cancel, const char **stage)
{
    *stage = "MIC RX";
    REQUIRE(live && tones == opens && !rx && !tx && !stop);
    rx = true;
    int16_t pcm[DMI_VOICE_SAMPLES];
    unsigned block = 0;
    uint32_t at = k_uptime_get_32();
    while (block * DMI_AUDIO_FRAME_MS < max_ms) {
        at += DMI_AUDIO_FRAME_MS;
        k_sleep(K_TIMEOUT_ABS_MS(at));
        ++block;
        ++mic_blocks;
        bool voice = block > 16 && block <= 30 && drains < goal;
        if (bridge && drains < goal) voice = bridge_input(pcm, drains, block);
        else for (int i = 0; i < DMI_VOICE_SAMPLES; ++i)
            pcm[i] = voice ? (i & 1 ? 9000 : -9000) : 0;
        if (voice) ++utterance;
        if (sink(ctx, pcm, DMI_VOICE_SAMPLES) < 0) break;
    }
    rx = false;
    return block * DMI_AUDIO_FRAME_MS;
}

static int16_t sample(unsigned index)
{
    /* Separate every turn, both halves of the block and the mouth poses. */
    unsigned step = (index / (5 * DMI_VOICE_SAMPLES)) % 3;
    /* Keep all three levels below the firmware envelope clamp, even on
     * the hundredth turn. A unique low bit checks the two half-blocks. */
    int amplitude = 260 + 2 * starts + step * 1450 + (index / BLOCK) % 2;
    return index & 1 ? amplitude : -amplitude;
}

int hw_spk_stream(int (*source)(void *, int16_t *, int), void *ctx,
                  const atomic_t *cancel, struct hw_say_stats *stats, void (*retired)(unsigned))
{
    int16_t pcm[BLOCK];
    REQUIRE(live && !rx && !tx && !stop);
    REQUIRE(sent >= CONFIG_DMIS31_PLAYBACK_PREROLL || answers == starts);
    tx = true;
    unsigned samples = 0, tail = 0;
    bool started = false;
    struct speaker_clock clock = {.retired = retired};
    unsigned released = 0;
    uint32_t at = k_uptime_get_32();
    for (;;) {
        int n = tail ? 0 : source(ctx, pcm, BLOCK);
        if (!tail && n <= 0 && !source(ctx, pcm, 0)) tail = CONFIG_DMIS31_SPEAKER_BLOCKS;
        if (n > 0) {
            REQUIRE(!stop && !rx && n == BLOCK);
            if (bridge) bridge_sound(pcm, n);
            else for (int i = 0; i < n; ++i) REQUIRE(pcm[i] == sample(samples + i));
            samples += n;
            ++played;
        }
        /* Model a full slab, including initial silence and the final drain. */
        REQUIRE(speaker_submitted(&clock, CONFIG_DMIS31_SPEAKER_BLOCKS,
                                  n > 0 ? (unsigned)n : 0, false));
        unsigned current = samples - clock.pending;
        /* Time the blackout from the last presentation event. Network pause
         * alone can be entirely hidden by the configured pre-roll and FIFO. */
        if (test("gap") && current != released &&
            current == (REPLY_FRAMES / 2) * DMI_VOICE_SAMPLES - BLOCK)
            gap_stamp = k_uptime_get_32();
        released = current;
        if (samples && !started) {
            if (samples > clock.pending) {
                REQUIRE(led == LED_SPEAK && !panel_has_text());
                panel_caption(muted_cc ? NULL : replies[item()]);
                last_play = k_uptime_get_32();
                started = true;
            } else {
                REQUIRE(led != LED_SPEAK && !panel_has_text());
            }
        }
        at += DMI_AUDIO_FRAME_MS / 2;
        k_sleep(K_TIMEOUT_ABS_MS(at));
        if (tail && !--tail) break;
    }
    REQUIRE(!clock.pending);
    k_msleep(40);
    REQUIRE(!rx);
    if (samples && samples == (bridge ? sent : reply_frames()) * DMI_VOICE_SAMPLES) ++drains;
    else REQUIRE(lost || stop);
    tx = false;
    return 0;
}

bool link_prepare(struct robot_profile *p)
{
    p->face.idle = IX_STATE_IDLE;
    p->subtitles = muted_cc ? 0x80 : 0x81;
    return true;
}
bool link_online(void) { return !lost || k_uptime_get_32() - lost >= 900; }
bool link_open(const struct robot_profile *p, dmi_voice_session_t *s, struct avatar *a)
{
    REQUIRE(link_online() && !live && !rx && !tx && !stop);
    live = true;
    sid[0] = ++opens;
    if (bridge) {
        REQUIRE(opens == 1);
        bridge_open(sid);
    }
    *a = p->face;
    turn = seq = part = utterance = 0;
    dmi_voice_init(s, sid);
    return true;
}
void link_close(void)
{
    REQUIRE(live && !rx && !tx);
    live = false;
    ++closes;
}

static int frame(uint8_t *buf, int type, int size)
{
    memcpy(buf, "R1\1", 3);
    buf[3] = type;
    memcpy(buf + 4, sid, sizeof sid);
    sys_put_be32(opens, buf + 20);
    sys_put_be32(turn, buf + 24);
    sys_put_be32(seq++, buf + 28);
    return DMI_VOICE_HEADER + size;
}
int link_wait(uint8_t *buf, int timeout) { return bridge ? bridge_read(buf) : frame(buf, DMI_VOICE_HELLO, 0); }
bool link_send(uint8_t *buf, int len)
{
    REQUIRE(live && len >= DMI_VOICE_HEADER && !memcmp(buf + 4, sid, sizeof sid));
    if (bridge) bridge_write(buf, len);
    if (buf[3] == DMI_VOICE_CANCEL) return stop;
    REQUIRE(!stop && !tx);
    if (buf[3] == DMI_VOICE_START) {
        REQUIRE(!part && (!starts || utterance));
        ++starts;
        ++turn;
        packets = seq = 0;
    } else if (buf[3] == DMI_VOICE_END) {
        REQUIRE(packets > 1 && utterance && led == LED_THINK);
        sent = 0;
        gap_stamp = 0;
        part = 1;
        ready = k_uptime_get_32() + 230;
        if (test("slow")) ready += starts * 13 % 37;
        utterance = 0;
    } else REQUIRE(buf[3] == DMI_VOICE_AUDIO && len == DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES);
    REQUIRE(sys_get_be32(buf + 24) == turn && sys_get_be32(buf + 28) == packets++);
    return true;
}

int link_read(uint8_t *buf, int timeout)
{
    if (!part || k_uptime_get_32() < ready) return 0;
    if (bridge) {
        int n = bridge_read(buf);
        if (buf[3] == DMI_VOICE_PCM) {
            ++sent;
            ready += DMI_AUDIO_FRAME_MS;
        } else if (buf[3] == DMI_VOICE_DONE) {
            ++answers;
            part = 0;
        }
        return n;
    }
    uint8_t *body = buf + DMI_VOICE_HEADER;
    if (test("empty") && turn == 1) {
        /* An authenticated error before transcript, then two fresh onsets.
         * No new socket, speaker samples or subtitles for the empty turn. */
        static const char reason[] = "NO_SPEECH";
        REQUIRE(!sent && !played && !panel_has_text() && part == 1);
        part = 0;
        memcpy(body, reason, sizeof(reason) - 1);
        return frame(buf, DMI_VOICE_ERROR, sizeof(reason) - 1);
    }
    if (part == 1 || part == 2) {
        bool user = part++ == 1;
        const char *text = user ? questions[item()] : replies[item()];
        body[0] = 0;
        memcpy(body + 1, text, strlen(text));
        return frame(buf, user ? DMI_VOICE_TRANSCRIPT : DMI_VOICE_REPLY, 1 + strlen(text));
    }
    if (part == 3) {
        ++part;
        sent = 0;
        body[0] = 0;
        sys_put_be16(reply_frames(), body + 1);
        memcpy(body + 3, replies[item()], strlen(replies[item()]));
        return frame(buf, DMI_VOICE_CAPTION, 3 + strlen(replies[item()]));
    }
    if (test("gap") && sent == REPLY_FRAMES / 2) {
        if (!gap_stamp || k_uptime_get_32() - gap_stamp < 3 * LCD_AUDIO_HOLD_MS) return 0;
        ready = k_uptime_get_32();
    }
    if (sent < reply_frames()) {
        for (int i = 0; i < DMI_VOICE_SAMPLES; ++i)
            sys_put_le16(sample(sent * DMI_VOICE_SAMPLES + i), body + 2 * i);
        ++sent;
        ready += DMI_AUDIO_FRAME_MS;
        return frame(buf, DMI_VOICE_PCM, DMI_AUDIO_FRAME_BYTES);
    }
    part = 0;
    ++answers;
    memcpy(body, "\0\0\1", 3);
    return frame(buf, DMI_VOICE_DONE, 3);
}

static void press(void)
{
    button(BTN_DOWN);
    k_msleep(80);
    button(BTN_UP | BTN_SHORT);
}

static void operator_task(void *a, void *b, void *c)
{
    /* The startup redraw can take longer than the initial operator delay. */
    REQUIRE(k_sem_take(&boot_finished, K_SECONDS(1)) == 0);
    REQUIRE(scenario && boot_tones == 1 && led == LED_IDLE && !opens && !mic_blocks);
    press();
    unsigned baseline = 0, moved = 0;
    unsigned checked = 0, shown = 0, changes = 0, listening = 0, thinking = 0;
    for (;;) {
        k_msleep(10);
        uint32_t now = k_uptime_get_32();
        REQUIRE(now < (bridge ? 120000 : 5000 * (goal + 1)));
        if (led == LED_SPEAK && tx) {
            uint32_t elapsed = now - last_play;
            if (shown != starts && (muted_cc || panel_has_text())) {
                REQUIRE(elapsed < 100);
                if (!muted_cc) max_delay = MAX(max_delay, elapsed);
                shown = starts;
                changes = panel_updates();
                baseline = panel_mouth_ink();
            }
            if (shown == starts && changes < panel_updates() && baseline != panel_mouth_ink())
                moved = starts;
            if (test("gap") && shown == starts) {
                if (sent == REPLY_FRAMES / 2 && gaps != starts && !panel_has_text()) {
                    REQUIRE(gap_stamp && now - gap_stamp >= LCD_AUDIO_HOLD_MS);
                    max_clear = MAX(max_clear, now - gap_stamp);
                    gaps = starts;
                }
                if (gaps == starts && sent > REPLY_FRAMES / 2 && panel_has_text())
                    resumes = starts;
            }
            if (muted_cc) REQUIRE(!panel_has_text());
            /* A two-frame reply ends before a second mouth pose. Verify
             * its caption during playback and every sample in the driver. */
            if ((test("brief") ? shown == starts : elapsed >= 180) && checked != starts) {
                checked = starts;
                REQUIRE(shown == starts);
                if (!bridge && !test("brief")) REQUIRE(moved == starts);
                if (starts <= 2 + test("empty")) panel_snapshot(item() ? "second" : "first");
                if (test("reconnect") && !lost) lost = now;
                if (test("stop") && !stop) {
                    press();
                    stop = true;
                    ended = k_uptime_get_32();
                }
            }
        } else if (led == LED_LISTEN && rx && listening != drains + opens) {
            k_msleep(100);
            REQUIRE(!panel_has_text());
            panel_caption(NULL);
            if (!listening) panel_snapshot("listening");
            listening = drains + opens;
            if (drains && !test("brief")) REQUIRE(moved == starts);
            if (test("gap") && drains) REQUIRE(gaps == starts && resumes == starts);
            if (drains == goal) {
                press();
                stop = true;
                ended = k_uptime_get_32();
            }
        } else if (led == LED_THINK && part && thinking != starts) {
            k_msleep(100);
            REQUIRE(!panel_has_text());
            if (!thinking) panel_snapshot("thinking");
            thinking = starts;
        } else if (led == LED_OOPS && lost && !saw_loss) {
            k_msleep(110);
            REQUIRE(!panel_has_text() && !live);
            panel_caption(NULL);
            panel_snapshot("offline");
            saw_loss = true;
        }
        if (stop && now >= ended + 500) break;
    }
    REQUIRE(!live && !rx && !tx && led == LED_IDLE && !panel_has_text());
    REQUIRE(opens == closes && tones == opens && opens == 1 + test("reconnect"));
    REQUIRE(saw_loss == test("reconnect") && shown == starts && thinking == starts);
    REQUIRE(checked == starts && (test("brief") || moved == starts));
    if (test("brief")) REQUIRE(played == 2 * reply_frames() * goal);
    REQUIRE(starts == drains + saw_loss + test("stop") + test("empty"));
    REQUIRE(answers == drains && drains == (test("stop") ? 0 : goal));
    panel_snapshot("muted");
    if (bridge) bridge_finish();
    if (test("gap")) printk("GAP hold_ms=%u clear_ms=%u resumed=%u\n",
                            LCD_AUDIO_HOLD_MS, max_clear, resumes);
    printk("PASS %s opens=%u starts=%u complete=%u blocks=%u " PANEL_COUNT "=%u caption_ms=%u moved=%u elapsed_ms=%u\n",
           scenario, opens, starts, drains, played, panel_updates(), max_delay, moved, k_uptime_get_32());
    nsi_exit(0);
}
K_THREAD_DEFINE(operator_id, 16384, operator_task, NULL, NULL, NULL, 12, 0, 400);
