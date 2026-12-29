/* SPDX-License-Identifier: Apache-2.0 */
/* Only the transport, board and display boundaries are simulated. The application
 * owns the real Zephyr threads, queues, voice detector and voice session state machine. */
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <nsi_main.h>
#include <stdlib.h>
#include <string.h>
#include "companion_ui.h"
#include "hw.h"
#include "practice.h"
#include "voice_link.h"

static const char *scenario;
static void (*button)(int);
static bool started, capturing, speaking, connected, muted;
static int opened, closed, starts, answers, played, cues, requests;
static int cancelled_at, frames_left, ready_cues;
static bool visible;
enum { CUE_COUNT = 24, CUE_FRAMES = 3 };
static int64_t disconnected_at, finished_at, stopped_at, retry_delay, listening_again_at;
static unsigned frame_idx, turn, seq, packets;
static int next = -1;
static uint8_t sid[16];
static dmi_face_state_t face;
static bool test(const char *name) { return !strcmp(scenario, name); }
static bool long_reply(void) { return (test("barge") || test("cancel_denied")) && turn == 1; }

static int close_status(uint16_t status)
{
    uint8_t code[2];
    sys_put_be16(status, code);
    return link_close_reason(code, sizeof code);
}

#define CHECK(condition) do { \
    if (!(condition)) { \
        printk("FAIL %s:%d %s t=%lld open=%d starts=%d replies=%d\n", \
               scenario, __LINE__, #condition, k_uptime_get(), opened, starts, answers); \
        nsi_exit(1); \
    } \
} while (0)

void hw_init(void (*callback)(int))
{
    scenario = getenv("SIM_SCENARIO");
    button = callback;
    CHECK(link_close_reason(NULL, 0) == -ESHUTDOWN);
    CHECK(close_status(1000) == -ESHUTDOWN && close_status(1008) == -ESHUTDOWN);
    CHECK(close_status(4002) == -ESHUTDOWN && close_status(4003) == -ESHUTDOWN);
    CHECK(close_status(1001) == -EIO && close_status(1011) == -EIO);
    CHECK(close_status(1012) == -EIO && close_status(1013) == -EIO);
}

static void press(void)
{
    button(BTN_DOWN);
    button(BTN_UP | BTN_SHORT);
}

void hw_volume(int percent) {}
static bool learning(void) { return !strncmp(scenario, "lesson_", 7); }
static int menus, accepted, spoken, mic, saved;
static bool visible;
static int64_t since;
static struct vpk voice;

static int toggled;
void ui_caption(enum caption_action action)
{
    CHECK(test("lesson_captions") && action == CHAT_CC);
    toggled++;
}

void ui_notice(const char *text)
{
    if (text && strchr(text, '\n')) {
        menus++;
        since = k_uptime_get();
    }
    visible = text != NULL;
}

int hw_file_part(const char *name, uint32_t off, void *dst, size_t n)
{
    CHECK(learning());
    return -ENOENT;
}

int hw_file_save(const char *name, const void *src, size_t n)
{
    CHECK(!strcmp(name, "DMIWORDS.BIN") && n == 40 && !memcmp(src, "RPG1", 4));
    if (mic) CHECK(!sys_get_le32((const uint8_t *)src + 8) && !sys_get_le16((const uint8_t *)src + 34));
    if (test("lesson_story")) CHECK(sys_get_le32((const uint8_t *)src + 8) == 3);
    ++saved;
    return 0;
}

bool hw_audio_out(void) { return true; }
const struct vpk *hw_voice(void) { return test("lesson_missing") ? NULL : &voice; }
bool tts_covers(const struct vpk *v, const char *s) { return v && *s; }
uint32_t tts_length_ms(const struct vpk *v, const char *s) { return 250; }
int hw_say(const char *s, void (*cb)(int), const atomic_t *stop, struct hw_say_stats *st)
{
    CHECK(learning() && !connected && !capturing);
    ++spoken;
    st->samples = 4000;
    k_msleep(250);
    return atomic_get(stop) ? -ECANCELED : 0;
}

int hw_listen(int ms, struct vad *v, const atomic_t *stop)
{
    CHECK(learning() && accepted && spoken == 1 && !connected);
    ++mic;
    return test("lesson_silence") ? VAD_NONE : VAD_END;
}

static void learn(int64_t now)
{
    static int stage, handled;
    static int64_t start;
    CHECK(!opened && !capturing && !starts);
    if (stage == 0) {
        stage = 1;
        start = now;
        button(BTN_DOWN);
    } else if (stage == 1 && now - start >= 3200) {
        button(BTN_LONG | BTN_UP);
        stage = 2;
    } else if (stage == 2 && menus > handled && now - since >= 100 && !test("lesson_timeout")) {
        int item = test("lesson_captions") ? 5 : test("lesson_story") ? 2 :
                   test("lesson_repeat") || test("lesson_silence") ? 3 : test("lesson_quiz") ? 4 : 1;
        handled = menus;
        if (menus < item) press();
        else {
            accepted++;
            companion_button(BTN_LONG);
        }
    } else if (test("lesson_cancel") && stage == 2 && spoken) {
        press();
        stage = 3;
    }
    if (!menus || visible || face != DMI_FACE_IDLE || now - since < 300) return;
    CHECK(toggled == test("lesson_captions"));
    bool abandoned = toggled || test("lesson_cancel") || test("lesson_missing") || test("lesson_timeout");
    CHECK(saved == !abandoned);
    CHECK(mic == (test("lesson_repeat") || test("lesson_silence")));
    if (test("lesson_story")) CHECK(spoken > 1);
    if (test("lesson_quiz")) CHECK(accepted == 2);
    if (test("lesson_timeout")) CHECK(!accepted && !spoken);
    printk("PASS %s words=%d mic=%d saves=%d\n", scenario, spoken, mic, saved);
    nsi_exit(0);
}
int ui_init(const struct robot_profile *p) { return 0; }
void ui_avatar(const struct avatar *a, const uint8_t *ix) { CHECK(a->idle == 64); }
void ui_clear(void) { visible = false; frames_left = 0; }
void ui_state(dmi_face_state_t state, unsigned mood)
{
    if (state == DMI_FACE_LISTENING && answers && !listening_again_at)
        listening_again_at = k_uptime_get();
    face = state;
}

void ui_text(bool ai, const uint8_t *data, size_t len, unsigned ms, bool lesson)
{
    CHECK(lesson && learning() && ai && len);
}

void ui_pcm(const uint8_t *meta, uint8_t level) { CHECK(false); }

void ui_speech(const struct speech_cue *cue, unsigned remaining,
               const uint8_t *meta, uint8_t level, unsigned mood)
{
    CHECK(IS_ENABLED(CONFIG_DMIS31_TURN_AUDIO) ? speaking && !capturing : capturing);
    CHECK(!meta && level && cue->len == 1);
    if (!frames_left) {
        CHECK(cue->frames == (test("queued") ? CUE_FRAMES : long_reply() ? 60 : 4));
        frames_left = cue->frames;
        ++cues;
    }
    CHECK(remaining == --frames_left);
    if (test("queued")) {
        CHECK(cue->text[0] == 'A' + played / CUE_FRAMES);
        CHECK(cues == 1 + played / CUE_FRAMES);
    } else {
        CHECK(cue->text[0] == 'A' && cues == starts - (test("interrupted") ? 1 : 0));
    }
    visible = true;
    ui_state(DMI_FACE_SPEAKING, mood);
}

#ifdef CONFIG_DMIS31_TURN_AUDIO
int hw_mic_stream(int max_ms, int (*sink)(void *, const int16_t *, int), void *ctx,
                  const atomic_t *stop, const char **stage)
{
    *stage = "MIC RX";
    int16_t pcm[DMI_VOICE_SAMPLES];
    CHECK(!capturing && !speaking && !muted && stop && !atomic_get(stop));
    capturing = true;
    int ms = 0;
    while (ms < max_ms) {
        k_msleep(DMI_AUDIO_FRAME_MS);
        ++frame_idx;
        unsigned silent = ((test("interrupted") && opened > 1) || test("delayed")) ? 25 : 0;
        bool voice = frame_idx > silent && frame_idx <= silent + 10;
        if (test("pause") && frame_idx > 1650 && frame_idx <= 1660) voice = true;
        for (int i = 0; i < DMI_VOICE_SAMPLES; i++)
            pcm[i] = voice ? (i & 1 ? 9000 : -9000) : 0;
        if (sink(ctx, pcm, DMI_VOICE_SAMPLES) < 0) break;
        ms += DMI_AUDIO_FRAME_MS;
    }
    capturing = false;
    return ms;
}

int hw_spk_stream(int (*src)(void *, int16_t *, int), void *ctx, const atomic_t *stop,
                  struct hw_say_stats *stats, void (*retired)(unsigned))
{
    enum { BLOCK = DMI_VOICE_SAMPLES / 2 };
    int16_t pcm[BLOCK];
    CHECK(!capturing && !speaking && !muted && !stop);
    speaking = true;
    unsigned blocks = 0;
    for (;;) {
        CHECK(!capturing);
        int n = src(ctx, pcm, BLOCK);
        if (n <= 0 && !src(ctx, pcm, 0)) break;
        if (n > 0) {
            CHECK(n == BLOCK && !muted);
            for (int i = 0; i < BLOCK; ++i) CHECK(pcm[i] == 3000 * turn);
            if (++blocks % 2 == 0) ++played;
        }
        k_msleep(DMI_AUDIO_FRAME_MS / 2);
        if (n > 0) retired((unsigned)n);
    }
    CHECK(blocks % 2 == 0);
    k_msleep(40); /* DMA drain. Capture must remain stopped. */
    CHECK(!capturing);
    speaking = false;
    return 0;
}
#else
int hw_duplex(bool (*period)(int16_t *, int16_t *, bool))
{
    int16_t mic[DMI_VOICE_SAMPLES], out[DMI_VOICE_SAMPLES] = {0};
    CHECK(!capturing && !muted);
    capturing = true;
    frame_idx = 0;
    for (;;) {
        k_msleep(20);
        ++frame_idx;
        /* After a broken turn, allow half a second of silence before new speech. */
        unsigned silent = ((test("interrupted") && opened > 1) || test("delayed")) ? 25 : 0;
        bool voice = frame_idx > silent && frame_idx <= silent + 10;
        if (test("pause") && frame_idx > 1650 && frame_idx <= 1660) voice = true;
        if ((test("barge") || test("cancel_denied")) && frame_idx > 55 && frame_idx <= 80)
            voice = true;
        for (int i = 0; i < DMI_VOICE_SAMPLES; i++)
            mic[i] = voice ? (i & 1 ? 9000 : -9000) : 0;
        if (!period(mic, out, true)) break;
        if (out[0]) {
            CHECK(out[0] == 3000 * turn && !muted);
            ++played;
        }
    }
    capturing = false;
    return 0;
}

#endif

bool link_prepare(struct robot_profile *p)
{
    p->face.idle = 64;
    p->language = 1;
    return true;
}

bool link_online(void)
{
    if (test("delayed")) return k_uptime_get() >= 1500;
    if (test("offline")) return closed == 0;
    return !(test("outage") && closed == 1 && k_uptime_get() - disconnected_at < 4800);
}

bool link_open(const struct robot_profile *p, dmi_voice_session_t *state, struct avatar *avatar)
{
    CHECK(!connected && !capturing && !muted);
    ++opened;
    if (test("unreachable")) return false;
    CHECK(link_online());
    if (test("expired") || test("pause")) CHECK(opened == 1);
    if (opened > 1) {
        retry_delay = k_uptime_get() - disconnected_at;
        if (test("outage")) CHECK(retry_delay >= 4800);
    }
    frame_idx = 0;
    connected = true;
    *avatar = p->face;
    sid[0] = opened;
    dmi_voice_init(state, sid);
    packets = turn = seq = 0;
    next = -1;
    finished_at = 0;
    return true;
}

void link_close(void)
{
    CHECK(!capturing && !speaking && connected);
    connected = false;
    disconnected_at = k_uptime_get();
    ++closed;
}

static int frame(uint8_t *buf, int kind, int size)
{
    memcpy(buf, "R1\1", 3);
    buf[3] = kind;
    memcpy(buf + 4, sid, sizeof sid);
    sys_put_be32(100 + opened, buf + 20);
    sys_put_be32(turn, buf + 24);
    sys_put_be32(seq++, buf + 28);
    return DMI_VOICE_HEADER + size;
}

int link_wait(uint8_t *buf, int timeout)
{
    CHECK(connected && !capturing);
    if (test("refused")) return close_status(1008);
    if (test("busy") && opened == 1) return close_status(1013);
    return frame(buf, DMI_VOICE_HELLO, 0);
}

bool link_send(uint8_t *buf, int len)
{
    CHECK(connected && len >= DMI_VOICE_HEADER);
    CHECK(!memcmp(buf + 4, sid, sizeof sid) && sys_get_be32(buf + 20) == 100 + opened);
    if (buf[3] == DMI_VOICE_CANCEL) {
        CHECK(long_reply() && !cancelled_at && played > 0 && played < 60);
        next = -2;
        cancelled_at = played;
        return true;
    }
    CHECK(!muted);
    if (buf[3] == DMI_VOICE_START) {
        CHECK(len == DMI_VOICE_HEADER + 5 && buf[DMI_VOICE_HEADER + 2] == 15);
        if ((test("interrupted") && opened > 1) || test("delayed")) CHECK(frame_idx >= 30);
        if (turn) {
            CHECK(turn == 1);
            CHECK((test("pause") && frame_idx >= 1655) || (test("barge") && cancelled_at));
        }
        finished_at = 0;
        packets = 0;
        ++turn;
        ++starts;
        seq = 0;
    } else if (buf[3] == DMI_VOICE_AUDIO) {
        CHECK(len == DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES);
    } else {
        CHECK(buf[3] == DMI_VOICE_END && packets >= 44 && packets < 80);
        next = 0;
        ++requests;
    }
    CHECK(sys_get_be32(buf + 24) == turn && sys_get_be32(buf + 28) == packets++);
    return true;
}

int link_read(uint8_t *buf, int timeout)
{
    CHECK(connected);
    if (test("interrupted") && opened == 1 && packets > 6) return -EIO;
    uint8_t *body = buf + DMI_VOICE_HEADER;
    if (finished_at && k_uptime_get() - finished_at > 400) {
        if (test("revoked")) return close_status(4003);
        if (test("pause") || test("idle")) return 0;
        if (test("expired")) {
            memcpy(body, "STALE_SESSION", 13);
            return frame(buf, DMI_VOICE_ERROR, 13);
        }
        return -EIO;
    }
    if (next == -2) {
        next = -1;
        if (test("cancel_denied")) {
            memcpy(body, "STALE_SESSION", 13);
            return frame(buf, DMI_VOICE_ERROR, 13);
        }
        return frame(buf, DMI_VOICE_CANCELLED, 0);
    }
    if (next < 0) return 0;
    if (test("queued") && next >= 2 && next < 2 + CUE_COUNT * (CUE_FRAMES + 1)) {
        if ((next++ - 2) % (CUE_FRAMES + 1) == 0) {
            body[0] = body[1] = 0;
            body[2] = CUE_FRAMES;
            body[3] = 'A' + ready_cues++;
            return frame(buf, DMI_VOICE_CAPTION, 4);
        }
        for (int i = 0; i < DMI_VOICE_SAMPLES; i++) sys_put_le16(3000, body + i * 2);
        return frame(buf, DMI_VOICE_PCM, DMI_AUDIO_FRAME_BYTES);
    }
    if (next >= 3 && next < (long_reply() ? 63 : 7)) {
        ++next;
        for (int i = 0; i < DMI_VOICE_SAMPLES; ++i) sys_put_le16(3000 * turn, body + i * 2);
        return frame(buf, DMI_VOICE_PCM, DMI_AUDIO_FRAME_BYTES);
    }
    switch (next++) {
    case 0:
        memcpy(body, "\0Q", 2);
        return frame(buf, DMI_VOICE_TRANSCRIPT, 2);
    case 1:
        memcpy(body, "\0A", 2);
        return frame(buf, DMI_VOICE_REPLY, 2);
    case 2:
        memcpy(body, "\0\0\4A", 4);
        if (long_reply()) body[2] = 60;
        return frame(buf, DMI_VOICE_CAPTION, 4);
    default:
        next = -1;
        ++answers;
        finished_at = k_uptime_get();
        memcpy(body, "\0\0\1", 3);
        if (test("last")) body[2] = 0;
        return frame(buf, DMI_VOICE_DONE, 3);
    }
}

static bool ready_to_mute(void)
{
    if (test("mute")) return closed == 1;
    if (test("repeated")) return answers == 6 && played == 24;
    if (test("pause")) return answers == 2 && played == 8;
    if (test("barge")) return cancelled_at && answers == 1 && played == cancelled_at + 4;
    if (test("delayed")) return answers == 1 && played == 4;
    return opened == 2 && answers == (test("outage") ? 2 : 1) && played == answers * 4;
}

void ui_sync(void)
{
    int64_t now = k_uptime_get();
    CHECK(now < 70000);
    if (learning()) { learn(now); return; }
    if (!started) {
        started = true;
        press();
        return;
    }
    bool failed = face == DMI_FACE_ERROR;
    if (test("queued")) {
        CHECK(!failed);
        if (!answers || face != DMI_FACE_LISTENING) return;
        CHECK(played == CUE_COUNT * CUE_FRAMES && ready_cues == cues && !visible);
        printk("PASS queued cues=%d audio_frames=%d\n", cues, played);
        nsi_exit(0);
    }
    if (test("unreachable")) {
        if (!failed) return;
        CHECK(opened == CONFIG_DMIS31_VOICE_RETRIES + 1 && !starts);
    } else if (test("expired") || test("refused") || test("revoked") || test("cancel_denied")) {
        if (!closed || now - disconnected_at < 1500) return;
        CHECK(closed == 1 && opened == 1 && starts == !test("refused") && failed);
        if (test("cancel_denied")) CHECK(cancelled_at > 0 && !answers);
    } else if (test("idle") || test("offline") || test("last")) {
        if (!closed || now - disconnected_at < 1500 || face != DMI_FACE_IDLE) return;
        CHECK(opened == 1 && starts == 1 && answers == 1);
        int64_t limit = CONFIG_DMIS31_VOICE_IDLE_SECONDS * MSEC_PER_SEC;
        if (test("last")) CHECK(now < 3000);
        else if (test("idle")) {
            /* The listening budget begins after playback. Neither the
             * utterance nor the observation delay consumes that budget. */
            CHECK(listening_again_at >= finished_at && finished_at > 0);
            int64_t listening = disconnected_at - listening_again_at;
            CHECK(listening >= limit && listening < limit + 2 * DMI_AUDIO_FRAME_MS);
        }
        else CHECK(now >= limit && now < limit + 2000);
    } else {
        CHECK(!failed);
        if (!muted) {
            if (!ready_to_mute()) return;
            if (test("repeated")) CHECK(retry_delay >= 500 && retry_delay < 600);
            if (test("pause") || test("barge")) CHECK(starts == 2 && opened == 1);
            if (test("interrupted")) CHECK(starts == 2 && requests == 1);
            muted = true;
            stopped_at = now;
            press();
            return;
        }
        if (now - stopped_at < 1500) return;
        CHECK(face == DMI_FACE_IDLE);
    }
    CHECK(!connected && !speaking && !capturing && answers + !!cancelled_at == cues);
    CHECK(played == 4 * answers + cancelled_at);
    printk("PASS %s opens=%d starts=%d answered=%d played=%d\n",
           scenario, opened, starts, answers, played);
    nsi_exit(0);
}
