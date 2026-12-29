/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include "companion_ui.h"
#include "voice_link.h"
#include "link_status.h"
#include "dmi_edge.h"
#include "dmi_audio.h"
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
#include "local_wake.h"
#endif
#include "hw.h"
#include "practice.h"
#ifdef CONFIG_DMIS31_AUDIO_CHECK
#include "audio_check.h"
#define TRACE_EXIT(cause, err) check_audio_exit(cause, err, 0)
#else
#define TRACE_EXIT(cause, err) ((void)0)
#endif
#ifdef CONFIG_DMIS31_FIELD_BUS
#include "field_bus.h"
#endif
#ifdef CONFIG_BOOTLOADER_MCUBOOT
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/sys/reboot.h>
#include "dmis31_update.h"
static atomic_t update_stop;
#ifdef CONFIG_DMIS31_AUTO_UPDATE
static atomic_t update_now;
#endif
static int64_t trial_end;

#endif

#define PSRAM __attribute__((section(".ext_ram.bss")))
#define BOOT_TALK DT_PROP_OR(DT_PATH(zephyr_user), dmi_boot_talk, 0)
BUILD_ASSERT(!BOOT_TALK || !IS_ENABLED(CONFIG_BOOTLOADER_MCUBOOT) ||
             IS_ENABLED(CONFIG_DMIS31_AUTO_UPDATE));
enum mode { MUTED, WAKE_ONLY, CONVERSATION, PRACTICE, UPDATE, TEACH_WAKE };
BUILD_ASSERT(CONFIG_DMIS31_LESSON_HOLD_MS > BUTTON_LONG_MS);
BUILD_ASSERT(CONFIG_DMIS31_LESSON_HOLD_MS < CONFIG_DMIS31_EXTENDED_HOLD_MS);
BUILD_ASSERT(CONFIG_DMIS31_FIRST_RETRY_MS <= CONFIG_DMIS31_MAX_RETRY_MS);
BUILD_ASSERT(CONFIG_DMIS31_CANCEL_POLL_MS <= CONFIG_DMIS31_CANCEL_MS);
enum { INPUT_DEPTH = CONFIG_DMIS31_INPUT_FRAMES, OUTPUT_DEPTH = CONFIG_DMIS31_OUTPUT_FRAMES };
BUILD_ASSERT(CONFIG_DMIS31_AUDIO_THREAD_PRIORITY < CONFIG_DMIS31_SESSION_THREAD_PRIORITY);
BUILD_ASSERT(CONFIG_DMIS31_SESSION_THREAD_PRIORITY < CONFIG_NUM_PREEMPT_PRIORITIES);
#ifdef CONFIG_DMIS31_TURN_AUDIO
BUILD_ASSERT(CONFIG_DMIS31_PLAYBACK_PREROLL <= OUTPUT_DEPTH);
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
/* Reserve one batch in addition to the longest permitted short write. */
BUILD_ASSERT(INPUT_DEPTH * DMI_AUDIO_FRAME_MS >= CONFIG_DMIS31_SEND_MS +
             CONFIG_DMIS31_UPLINK_FRAMES * DMI_AUDIO_FRAME_MS);
#endif
#endif
struct captured {
    int16_t mic[DMI_VOICE_SAMPLES], reference[DMI_VOICE_SAMPLES];
#ifndef CONFIG_DMIS31_TURN_AUDIO
    bool discontinuity;
#endif
};
struct reply_pose {
    uint8_t meta[29], mood, cue, level;
    uint16_t remaining;
};
struct reply {
    int16_t pcm[DMI_VOICE_SAMPLES];
    struct reply_pose pose;
};
#ifdef CONFIG_DMIS31_TURN_AUDIO
/* One source frame per occupied slab at most, plus the frame being filled. */
enum { POSE_DEPTH = CONFIG_DMIS31_SPEAKER_BLOCKS + 1 };
static struct {
    struct reply_pose poses[POSE_DEPTH];
    unsigned head, count, offset;
    atomic_val_t generation;
    bool invalid;
} presentation;
#else
enum { POSE_DEPTH = 1 };
#endif
BUILD_ASSERT(OUTPUT_DEPTH + POSE_DEPTH + 1 <= UINT8_MAX);
static struct {
    struct robot_profile profile;
    struct avatar avatar;
    dmi_voice_session_t session;
    dmi_voice_interrupt_t gate;
    edge_audio_t clean;
    edge_listener_t local;
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    struct wake_samples learned, trial;
#endif
    uint8_t tx[DMI_VOICE_MAX], rx[DMI_VOICE_MAX];
    struct captured input;
    struct captured rec[INPUT_DEPTH];
    struct reply play[OUTPUT_DEPTH];
    /* Retain the cues referenced by the jitter buffer, TX and the writer. */
    struct speech_cue cues[OUTPUT_DEPTH + POSE_DEPTH + 1];
} d PSRAM;
static struct k_msgq capture, playback;
static atomic_t mode, current, failure, draining, generation;
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
static atomic_t consumed_frames;
#endif
/* Written by the codec owner while a session is running. The session
 * thread reads the failure only after joining the audio worker. */
static const char *audio_stage;
static int audio_result;
static atomic_t wake_enabled;
static bool provisioned;
static K_SEM_DEFINE(run, 0, 1);
static K_SEM_DEFINE(audio_start, 0, 1);
static K_SEM_DEFINE(audio_end, 0, 1);
static K_THREAD_STACK_DEFINE(audio_stack, 6144);
static K_THREAD_STACK_DEFINE(network_stack, 49152);
static struct k_thread sound, network;

#if defined(CONFIG_DMIS31_USB_TRACE) || (defined(CONFIG_DMIS31_LAB_COUNTERS_UNTIL) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0)
static struct {
    atomic_t down, up, short_press, frames, errors, voice, segments, wake;
    atomic_t learned, attempts, connected, hello, played, captions;
} counts;
#define COUNT(field) atomic_inc(&counts.field)
#else
#define COUNT(field) ((void)0)
#endif

#ifdef CONFIG_DMIS31_USB_TRACE
#include <zephyr/drivers/uart.h>
/* Only local stage codes and cumulative counts. No shell, RX handler,
 * data from the microphone, user text, identifiers or server messages. */
static K_MUTEX_DEFINE(trace_lock);
static char trace_stage[160] = "BOOT";

static void trace_connection(const char *stage)
{
    k_mutex_lock(&trace_lock, K_FOREVER);
    snprintk(trace_stage, sizeof trace_stage, "%s", stage);
    for (char *p = trace_stage; *p; p++) if (*p == '\n') *p = ' ';
    k_mutex_unlock(&trace_lock);
}

static void report_counters(void)
{
    static int64_t due;
    const struct device *port = DEVICE_DT_GET(DT_NODELABEL(s31_trace));
    uint32_t dtr;
    int64_t now = k_uptime_get();
    if (now < due || !BOOT_TALK || !provisioned) return;
    due = now + CONFIG_DMIS31_REPORT_MS;
    if (!device_is_ready(port) || uart_line_ctrl_get(port, UART_LINE_CTRL_DTR, &dtr) || !dtr)
        return;
    char line[320];
    if (k_mutex_lock(&trace_lock, K_NO_WAIT)) return;
    int len = snprintk(line, sizeof line,
        CONFIG_DMIS31_STATUS_LABEL " %us %s M%d K%d W%d H%d F%d P%d C%d E%d\r\n",
        (unsigned)(now / MSEC_PER_SEC), trace_stage, (int)atomic_get(&mode),
        (int)atomic_get(&counts.short_press), (int)atomic_get(&counts.connected),
        (int)atomic_get(&counts.hello), (int)atomic_get(&counts.frames),
        (int)atomic_get(&counts.played), (int)atomic_get(&counts.captions),
        (int)atomic_get(&counts.errors));
    k_mutex_unlock(&trace_lock);
    if (len > 0 && len < sizeof line)
        for (int i = 0; i < len; ++i) uart_poll_out(port, line[i]);
}
#else
#define trace_connection(stage) ((void)0)
#if defined(CONFIG_DMIS31_LAB_COUNTERS_UNTIL) && CONFIG_DMIS31_LAB_COUNTERS_UNTIL > 0
#include <zephyr/net/socket.h>
#include <zephyr/sys/clock.h>
static void report_counters(void)
{
    static int64_t due;
    static bool finished;
    int64_t now = k_uptime_get();
    if (!provisioned || finished || now < due || !BOOT_TALK) return;
    due = now + CONFIG_DMIS31_REPORT_MS;
    struct timespec utc;
    if (sys_clock_gettime(SYS_CLOCK_REALTIME, &utc) ||
        now >= CONFIG_DMIS31_COUNTER_UPTIME_S * MSEC_PER_SEC ||
        utc.tv_sec >= CONFIG_DMIS31_LAB_COUNTERS_UNTIL ||
        utc.tv_sec < CONFIG_DMIS31_LAB_COUNTERS_UNTIL - CONFIG_DMIS31_COUNTER_WINDOW_S) {
        finished = true;
        return;
    }
    struct net_sockaddr_in dst = {
        .sin_family = NET_AF_INET,
        .sin_port = net_htons(CONFIG_DMIS31_COUNTER_PORT),
    };
    struct net_in_addr local;
    if (!link_online() || net_addr_pton(NET_AF_INET, d.profile.host, &dst.sin_addr) ||
        net_addr_pton(NET_AF_INET, CONFIG_DMIS31_LAB_IPV4, &local) ||
        !net_ipv4_is_private_addr(&dst.sin_addr) ||
        memcmp(local.s4_addr, dst.sin_addr.s4_addr, 3) ||
        !dst.sin_addr.s4_addr[3] || dst.sin_addr.s4_addr[3] == 255) return;
    int fd = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);
    if (fd < 0) return;
    char data[192];
    int len = snprintk(data, sizeof data,
        CONFIG_DMIS31_STATUS_LABEL " %u %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d",
        (unsigned)(now / MSEC_PER_SEC), (int)atomic_get(&mode),
        (int)atomic_get(&counts.down), (int)atomic_get(&counts.up),
        (int)atomic_get(&counts.short_press), (int)atomic_get(&counts.frames),
        (int)atomic_get(&counts.errors), (int)atomic_get(&counts.voice),
        (int)atomic_get(&counts.segments), (int)atomic_get(&counts.wake),
        (int)atomic_get(&counts.learned), (int)atomic_get(&counts.attempts),
        (int)atomic_get(&counts.connected), (int)atomic_get(&counts.hello),
        (int)atomic_get(&counts.played), (int)atomic_get(&counts.captions));
#ifdef CONFIG_DMIS31_USB_CLOCK
    if (len > 0 && len < sizeof data)
        len += snprintk(data + len, sizeof(data) - len, " %u", ui_boot_pixels());
#endif
    if (len > 0 && len < sizeof data)
        zsock_sendto(fd, data, len, ZSOCK_MSG_DONTWAIT, (struct net_sockaddr *)&dst, sizeof dst);
    zsock_close(fd);
}
#else
#define report_counters() ((void)0)
#endif
#endif


static void mute(void)
{
    atomic_set(&mode, MUTED);
    atomic_inc(&generation);
    k_msgq_purge(&playback);
    practice_stop();
#ifdef CONFIG_BOOTLOADER_MCUBOOT
    atomic_set(&update_stop, 1);
#endif
}

void companion_button(int flags)
{
    if (!(flags & (BTN_SHORT | BTN_LONG))) return;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (check_audio_active()) {
        check_audio_cancel();
        mute();
        return;
    }
#endif
    if (flags & BTN_SHORT) COUNT(short_press);

    if (atomic_get(&mode) == PRACTICE && practice_input((flags & BTN_LONG) != 0)) return;
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    if (flags & BTN_LONG) {
        if (atomic_get(&mode) != MUTED) {
            atomic_clear(&wake_enabled);
            mute();
        } else if (!atomic_get(&current)) {
            atomic_set(&wake_enabled, 1);
            atomic_set(&mode, WAKE_ONLY);
            k_sem_give(&run);
        }
        return;
    }
    if (atomic_cas(&mode, WAKE_ONLY, CONVERSATION)) return;
#endif
    if (atomic_get(&mode) != MUTED) {
        mute();
    } else if (!atomic_get(&current)) {
        atomic_set(&mode, flags & BTN_LONG ? WAKE_ONLY : CONVERSATION);
        k_sem_give(&run);
    }
}

/* Resolve a long press only on release. Leave BOOT released during reset.
 * The extended hold requests an approved update on signed images only. */
static void board_button(int flags)
{
    static uint32_t down;
    static bool held;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    static bool cancelled;
    if ((flags & BTN_DOWN) && check_audio_active()) {
        cancelled = true;
        check_audio_cancel();
        mute();
    }
    if (cancelled) {
        if (flags & BTN_UP) cancelled = false;
        return;
    }
#endif
    if (flags & BTN_DOWN) {
        COUNT(down);
        down = k_uptime_get_32();
        held = false;
    }
    if (flags & BTN_LONG) held = true;
    if (!(flags & BTN_UP)) return;
    COUNT(up);
    uint32_t duration = k_uptime_get_32() - down;
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    /* Direct boot only. Never take the signed image's OTA gesture. */
    if (BOOT_TALK && held && duration >= CONFIG_DMIS31_EXTENDED_HOLD_MS &&
        atomic_cas(&mode, WAKE_ONLY, TEACH_WAKE)) return;
#endif
    if (held && duration >= CONFIG_DMIS31_LESSON_HOLD_MS && duration < CONFIG_DMIS31_EXTENDED_HOLD_MS &&
        ((atomic_get(&mode) == MUTED && !atomic_get(&current)) ||
         (IS_ENABLED(CONFIG_DMIS31_LOCAL_WAKE_IDLE) && atomic_get(&mode) == WAKE_ONLY))) {
        companion_lesson();
        return;
    }
#ifdef CONFIG_BOOTLOADER_MCUBOOT
    if (held && duration >= CONFIG_DMIS31_EXTENDED_HOLD_MS && atomic_get(&mode) == MUTED) {
        if (!provisioned || atomic_get(&current)) return;
#ifdef CONFIG_DMIS31_AUTO_UPDATE
        /* Wake the existing idle owner. Do not enter wake-word mode, create
         * another socket or turn an unchanged image into a voice error. */
        atomic_set(&update_now, 1);
#else
        if (!atomic_cas(&mode, MUTED, UPDATE)) return;
        atomic_clear(&update_stop);
#endif
        k_sem_give(&run);
        return;
    }
#endif
    companion_button(held ? BTN_LONG : BTN_SHORT);
}

void companion_lesson(void)
{
    if (IS_ENABLED(CONFIG_DMIS31_LOCAL_WAKE_IDLE) &&
        atomic_cas(&mode, WAKE_ONLY, PRACTICE)) return;
    if (!atomic_get(&current) && atomic_cas(&mode, MUTED, PRACTICE)) {
        practice_prepare();
        k_sem_give(&run);
    } else {
        mute();
    }
}

static bool running(void)
{
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (check_audio_expired()) return false;
#endif
    return atomic_get(&mode) != MUTED && !atomic_get(&failure);
}

static void show_reply(const struct reply_pose *pose)
{
    ui_speech(&d.cues[pose->cue], pose->remaining, pose->meta[0] ? pose->meta : NULL,
              pose->level, pose->mood);
}

static void played_reply(void)
{
    COUNT(played);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    check_audio_played();
#endif
}

#ifdef CONFIG_DMIS31_TURN_AUDIO
/* Called on the audio thread after the I2S driver releases source samples.
 * Publish once at the first released block. Count only full voice periods. */
static void retired_samples(unsigned n)
{
    if (!running() || presentation.generation != atomic_get(&generation)) return;
    if (!presentation.count || !n || n > DMI_VOICE_SAMPLES - presentation.offset) {
        presentation.invalid = true;
        return;
    }
    if (!presentation.offset) show_reply(&presentation.poses[presentation.head]);
    presentation.offset += n;
    if (presentation.offset == DMI_VOICE_SAMPLES) {
        played_reply();
        presentation.head = (presentation.head + 1) % POSE_DEPTH;
        presentation.count--;
        presentation.offset = 0;
    }
}
#endif

static bool dequeue_reply(int16_t *out)
{
    struct reply p;
#ifdef CONFIG_DMIS31_TURN_AUDIO
    if (presentation.count >= POSE_DEPTH || presentation.invalid) {
        presentation.invalid = true;
        atomic_set(&failure, 1);
        return false;
    }
#endif
    if (k_msgq_get(&playback, &p, K_NO_WAIT) == 0) {
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
        /* WSS flow control tracks free queue slots, not the hardware clock. */
        atomic_inc(&consumed_frames);
#endif
        memcpy(out, p.pcm, sizeof p.pcm);
        p.pose.level = dmi_face_pcm_level(out, DMI_VOICE_SAMPLES, 1);
#ifdef CONFIG_DMIS31_TURN_AUDIO
        unsigned tail = (presentation.head + presentation.count) % POSE_DEPTH;
        presentation.poses[tail] = p.pose;
        presentation.count++;
#else
        show_reply(&p.pose);
        played_reply();
#endif
        return true;
    }
    return false;
}

#ifdef CONFIG_DMIS31_TURN_AUDIO
#include "turn_stream.h"

static K_SEM_DEFINE(direction_change, 0, 1);

static int listen_stream(int ms, int (*sink)(void *, const int16_t *, int), void *ctx)
{
    return hw_mic_stream(ms, sink, ctx, &failure, &audio_stage);
}

static int speak_stream(int (*src)(void *, int16_t *, int), void *ctx)
{
    struct hw_say_stats stats = {0};
    audio_stage = "PLAY";
    memset(&presentation, 0, sizeof(presentation));
    presentation.generation = atomic_get(&generation);
    int rc = hw_spk_stream(src, ctx, NULL, &stats, retired_samples);
    if (!rc && (presentation.invalid || (running() && presentation.count))) rc = -EIO;
    memset(&presentation, 0, sizeof(presentation));
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (!rc) check_audio_drained(stats.samples, stats.late_blocks,
                                 stats.empty_blocks, stats.longest_empty);
#endif
    return rc;
}

static bool submit_mic(const int16_t *mic)
{
    struct captured in = {0};
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (check_audio_active()) {
        if (!check_audio_capture(in.mic, mic, ARRAY_SIZE(in.mic))) return true;
    } else
#endif
    {
        memcpy(in.mic, mic, sizeof in.mic);
#if CONFIG_DMIS31_MIC_GAIN_MAX > 1 && !defined(CONFIG_DMIS31_LOCAL_WAKE_IDLE)
        hw_level_speech(in.mic, ARRAY_SIZE(in.mic));
#endif
    }
    COUNT(frames);
    if (k_msgq_put(&capture, &in, K_NO_WAIT) == 0) return true;
    audio_stage = "MIC QUEUE";
    return false;
}

static void wait_direction(void)
{
    k_sem_take(&direction_change, K_FOREVER);
}

static struct turn_stream turns = {
    .running = running, .capture = submit_mic, .play = dequeue_reply,
    .wait = wait_direction, .listen = listen_stream, .speak = speak_stream,
};

static void select_direction(enum turn_phase phase)
{
    atomic_store(&turns.phase, phase);
    k_sem_give(&direction_change);
}
#else
/* Both queues have a single producer and a single consumer. Overflow is a
 * cancelled turn, never an utterance silently shortened in the middle. */
static bool period(int16_t *mic, int16_t *out, bool continuous)
{
    static atomic_val_t last;
    if (!running()) return false;
    atomic_val_t current_generation = atomic_get(&generation);
    struct captured in = {.discontinuity = !continuous || last != current_generation};
    last = current_generation;
    memcpy(in.mic, mic, sizeof in.mic);
    /* Snapshot the actual post-volume TX block before dequeue replaces it. */
    if (!in.discontinuity) memcpy(in.reference, out, sizeof in.reference);
    COUNT(frames);
    if (dequeue_reply(out)) {
        atomic_set(&draining, 4);
    } else {
        memset(out, 0, DMI_AUDIO_FRAME_BYTES);
        if (atomic_get(&draining)) atomic_dec(&draining);
    }
    if (k_msgq_put(&capture, &in, K_NO_WAIT)) {
        atomic_set(&failure, 1);
        return false;
    }
    return running();
}

#endif

static void io_task(void *a, void *b, void *c)
{
    for (;;) {
        k_sem_take(&audio_start, K_FOREVER);
        audio_stage = "AUDIO";
#ifdef CONFIG_DMIS31_TURN_AUDIO
        int rc = turn_stream_run(&turns);
#else
        int rc = hw_duplex(period);
#endif
        audio_result = rc;
        if (rc < 0) {
            COUNT(errors);
            atomic_set(&failure, 1);
        }
        k_sem_give(&audio_end);
    }
}

static void begin_io(void)
{
    k_msgq_purge(&capture);
    k_msgq_purge(&playback);
    atomic_inc(&generation);
    atomic_set(&draining, 0);
#ifdef CONFIG_DMIS31_TURN_AUDIO
    k_sem_reset(&direction_change);
    atomic_store(&turns.phase, TURN_RX);
#endif
    k_sem_give(&audio_start);
}

static void end_io(void)
{
    atomic_set(&failure, 1);
#ifdef CONFIG_DMIS31_TURN_AUDIO
    k_sem_give(&direction_change);
#endif
    k_sem_take(&audio_end, K_FOREVER);
    k_msgq_purge(&capture);
    k_msgq_purge(&playback);
    memset(d.rec, 0, sizeof d.rec);
    memset(d.play, 0, sizeof d.play);
    memset(d.cues, 0, sizeof d.cues);
    memset(&d.input, 0, sizeof d.input);
    memset(&d.gate, 0, sizeof d.gate);
    memset(&d.clean, 0, sizeof d.clean);
    memset(&d.local, 0, sizeof d.local);
    ui_clear();
    memset(d.rx, 0, sizeof d.rx);
    memset(d.tx, 0, sizeof d.tx);
    atomic_set(&failure, 0);
}

#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
static void teach_prompt(unsigned step)
{
    char label[sizeof(CONFIG_DMIS31_TEACH_PROMPT) + 24];
    snprintk(label, sizeof label, "%s\n%u / %u", CONFIG_DMIS31_TEACH_PROMPT,
             step + 1, (unsigned)WAKE_EXAMPLES);
    ui_notice(label);
}

static void teach_wake(void)
{
    int64_t deadline = k_uptime_get() + CONFIG_DMIS31_TEACH_MS;
    unsigned rejected = 0;
    teach_prompt(0);
    begin_io();
    while (running() && atomic_get(&mode) == TEACH_WAKE && k_uptime_get() < deadline) {
        if (k_msgq_get(&capture, &d.input, K_MSEC(CONFIG_DMIS31_WAKE_POLL_MS))) continue;
        float features[EDGE_DIM];
        if (!wake_vector(&d.local, d.input.mic, features)) continue;
        COUNT(segments);
        if (!wake_teach(&d.trial, features)) {
            if (++rejected >= CONFIG_DMIS31_TEACH_REJECTIONS) {
                memset(&d.trial, 0, sizeof d.trial);
                rejected = 0;
                teach_prompt(0);
            } else ui_notice(CONFIG_DMIS31_TEACH_RETRY);
            continue;
        }
        if (d.trial.count == WAKE_EXAMPLES) break;
        teach_prompt(d.trial.count);
    }
    bool complete = running() && d.trial.count == WAKE_EXAMPLES;
    end_io();
    if (complete) {
        COUNT(learned);
        d.learned = d.trial;
    }
    memset(&d.trial, 0, sizeof d.trial);
    if (atomic_get(&mode) == TEACH_WAKE) {
        ui_notice(complete ? CONFIG_DMIS31_TEACH_DONE : CONFIG_DMIS31_TEACH_INCOMPLETE);
        k_msleep(CONFIG_DMIS31_TEACH_RESULT_MS);
    }
    ui_notice(NULL);
}
#endif

static void wake_only(void)
{
    const unsigned standby = IS_ENABLED(CONFIG_DMIS31_LOCAL_WAKE_IDLE)
        ? DMI_FACE_IDLE : DMI_FACE_SLEEPING;
    ui_state(standby, 0);
    begin_io();
    while (running() && atomic_get(&mode) == WAKE_ONLY) {
        if (k_msgq_get(&capture, &d.input, K_MSEC(CONFIG_DMIS31_WAKE_POLL_MS))) continue;
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
        float features[EDGE_DIM];
        bool ready = wake_vector(&d.local, d.input.mic, features);
        if (ready) COUNT(segments);
        if (d.local.segment.voiced == 4 && !d.local.segment.quiet) {
            COUNT(voice);
            ui_state(DMI_FACE_CURIOUS, 0);
        }
        if (!d.local.segment.count) ui_state(standby, 0);
        if (ready && wake_matches(&d.learned, features) && provisioned) {
            COUNT(wake);
            atomic_cas(&mode, WAKE_ONLY, CONVERSATION);
            break;
        }
#else
        edge_word_t cmd = edge_listen(&d.local, d.input.mic);
        if (cmd == EDGE_WAKE) {
            ui_state(DMI_FACE_LISTENING, 0);
            if (provisioned && link_online()) {
                atomic_cas(&mode, WAKE_ONLY, CONVERSATION);
                break;
            }
        } else if (cmd == EDGE_STOP || cmd == EDGE_SLEEP) {
            mute();
        } else if (cmd == EDGE_SOFTER || cmd == EDGE_LOUDER) {
            int step = CONFIG_DMIS31_VOLUME_STEP;
            d.profile.volume = CLAMP((int)d.profile.volume + (cmd == EDGE_LOUDER ? step : -step),
                                     0, 100);
            hw_volume(d.profile.volume);
        } else if (cmd == EDGE_SMILE || cmd == EDGE_LEFT || cmd == EDGE_RIGHT) {
            ui_state(cmd == EDGE_SMILE ? DMI_FACE_HAPPY : DMI_FACE_CURIOUS, 0);
            if (cmd != EDGE_SMILE) ui_pcm((uint8_t[29]){cmd == EDGE_LEFT ? 17 : 18}, 0);
        } else if (d.local.window == 0) ui_state(standby, 0);
#endif
    }
    bool retry_local = atomic_get(&failure) && atomic_get(&wake_enabled) &&
                       atomic_get(&mode) == WAKE_ONLY;
    if (atomic_get(&failure)) mute();
    end_io();
    if (retry_local) k_msleep(CONFIG_DMIS31_WAKE_RETRY_MS);
    if (atomic_get(&mode) == PRACTICE) practice_prepare();
}

/* All microphone input, including onset preroll, follows the same path.
 * The batched transport accounts sent frames only after the TLS write. */
static bool send_input(dmi_voice_session_t *s, const int16_t *pcm)
{
    int n = dmi_voice_capture(s, d.tx, pcm);
    if (!n || !link_send(d.tx, n)) return false;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    check_audio_input(k_msgq_num_used_get(&capture), s->voiced, s->quiet,
                      pcm, DMI_VOICE_SAMPLES);
#endif
    return true;
}

static bool start_turn(void)
{
    dmi_voice_session_t *s = &d.session;
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
    atomic_set(&consumed_frames, 0);
#endif
    ui_clear();
    ui_state(DMI_FACE_LISTENING, 0);
    int n = dmi_voice_start_captions(s, d.tx, s->mode, s->language, d.avatar.voice, d.profile.speed);
    if (!n || !link_send(d.tx, n)) return false;
    unsigned count = d.gate.count;
    for (unsigned i = count - MIN(count, DMI_VOICE_PREROLL); i < count; i++) {
        if (!running() || !send_input(s, d.gate.input[i % DMI_VOICE_PREROLL]))
            return false;
    }
    memset(&d.gate, 0, sizeof d.gate);
    return true;
}

static bool interrupt_turn(void)
{
    dmi_voice_session_t *s = &d.session;
    k_msgq_purge(&playback);
    atomic_inc(&generation);
    ui_clear();
    ui_state(DMI_FACE_LISTENING, 0);
    if (s->face == DMI_FACE_IDLE) return start_turn();
    if (!link_send(d.tx, dmi_voice_cancel(s, d.tx))) return false;
    int64_t deadline = k_uptime_get() + CONFIG_DMIS31_CANCEL_MS;
    int64_t left;
    while (running() && (left = deadline - k_uptime_get()) > 0) {
        int n = link_read(d.rx, MIN(left, CONFIG_DMIS31_CANCEL_POLL_MS));
        if (n == -ESHUTDOWN) s->face = DMI_FACE_ERROR;
        if (n < 0) break;
        if (n >= DMI_VOICE_HEADER && d.rx[3] == DMI_VOICE_ERROR) {
            if (dmi_voice_receive(s, d.rx, n) != DMI_VOICE_IGNORE) break;
            continue;
        }
        if (n && dmi_voice_cancel_ack(s, d.rx, n)) return start_turn();
    }
    return false;
}

/* Process microphone frames even while the server is returning sound. */
static bool microphone(void)
{
    dmi_voice_session_t *s = &d.session;
    int16_t *mic = d.input.mic;
    bool replying = s->face == DMI_FACE_SPEAKING || atomic_get(&draining);
#ifndef CONFIG_DMIS31_TURN_AUDIO
    if (d.input.discontinuity) {
        edge_echo_reset(&d.clean);
        if (replying) {
            memset(&d.gate, 0, sizeof d.gate);
            return true;
        }
    }
#endif
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    /* The quiet ES8311 input can fall below the voice onset threshold.
     * Leave echo cancellation and interruption levels unchanged. */
    if (!replying) local_mic_gain(mic, 4);
#endif
    edge_clean(&d.clean, mic, replying ? d.input.reference : NULL);
    if (s->face == DMI_FACE_LISTENING) {
        if (!send_input(s, mic)) return false;
        if (dmi_voice_endpoint(s)) {
#ifdef CONFIG_DMIS31_TURN_AUDIO
            select_direction(TURN_WAIT);
#endif
            ui_state(DMI_FACE_THINKING, 0);
            bool sent = link_send(d.tx, dmi_voice_end(s, d.tx));
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            check_audio_end(sent);
#endif
            if (!sent) return false;
        }
    } else if (replying) {
        int16_t stereo[2 * DMI_VOICE_SAMPLES] = {0}, output[2 * DMI_VOICE_SAMPLES] = {0};
        for (int i = 0; i < DMI_VOICE_SAMPLES; ++i) {
            stereo[2*i] = mic[i];
            output[2*i] = d.input.reference[i];
        }
        if (dmi_voice_interrupted(&d.gate, stereo, output)) return interrupt_turn();
    } else if (s->face == DMI_FACE_IDLE) {
        bool opened = dmi_voice_onset(&d.gate, mic);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        check_audio_onset(mic, DMI_VOICE_SAMPLES, d.gate.loud, opened);
#endif
        if (opened) return start_turn();
    }
    return true;
}

/* A dropped link ends the transport, not the user's listening window.
 * Only a completed reply restores the online retry budget. */
BUILD_ASSERT(CONFIG_DMIS31_FIRST_RETRY_MS <= CONFIG_DMIS31_MAX_RETRY_MS);
struct reconnect {
    int64_t idle_until;
    int delay_ms;
    unsigned failures, empty_turns;
    bool await_speech;
};

static int64_t idle_deadline(void)
{
    return k_uptime_get() + CONFIG_DMIS31_VOICE_IDLE_SECONDS * MSEC_PER_SEC;
}

#ifdef CONFIG_DMIS31_LINK_CHECK
static const char *turn_error;

static const char *sound_error(const char *stage, int rc)
{
    static char detail[sizeof(CONFIG_DMIS31_STATUS_LABEL) + 32];

    snprintk(detail, sizeof detail, LINK_STATUS("%s %d"), stage, rc);
    return detail;
}

/* Keep all probes on the session thread. A button press during DHCP is
 * consumed by the normal loop. The probe never signals audio_start. */
static void check_connection(void)
{
    if (!provisioned || atomic_get(&mode) != MUTED) return;
    while (!link_online()) {
        const char *status = link_wait_status();
        trace_connection(status);
        ui_notice(status);
        if (!k_sem_take(&run, K_MSEC(CONFIG_DMIS31_LAN_POLL_MS))) {
            k_sem_give(&run);
            return;
        }
    }
    trace_connection("TLS");
    ui_notice(LINK_STATUS("TLS"));
    bool ready = link_probe_tls(&d.profile);
    if (!ready) {
        trace_connection(link_failure());
        ui_notice(link_failure());
        return;
    }
    trace_connection("TLS OK");
    ui_notice(LINK_STATUS("TLS OK"));
    if (!k_sem_take(&run, K_MSEC(CONFIG_DMIS31_STATUS_MS))) k_sem_give(&run);
    ui_notice(NULL);
}
#endif

static bool conversation(struct reconnect *retry)
{
    dmi_voice_session_t *s = &d.session;
    int n;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (check_audio_active()) {
        if (!s->epoch || s->face != DMI_FACE_IDLE) return false;
    } else
#endif
    {
        n = link_wait(d.rx, CONFIG_DMIS31_HANDSHAKE_MS);
        if (n == -ESHUTDOWN) return true;
        if (n < DMI_VOICE_HEADER || dmi_voice_receive(s, d.rx, n) != DMI_VOICE_OK ||
            !s->epoch) return false;
    }
    COUNT(hello);
    trace_connection("HELLO");
    if (!running() || k_uptime_get() >= retry->idle_until) {
        mute();
        return true;
    }
    s->mode = d.profile.activity;
    s->language = d.profile.language;
    const uint8_t *ix = s->interaction;
    if (ix[IX_OFFSET_VERSION]) {
        d.avatar.mode = ix[IX_OFFSET_FACE_MODE];
        d.avatar.idle = ix[IX_OFFSET_IDLE_POSE];
        d.avatar.tint = ix[IX_OFFSET_EYE_TINT];
        d.avatar.style = ix[IX_OFFSET_TEMPERAMENT];
        if (ix[IX_OFFSET_VOICE_STYLE] < IX_VOICES) d.avatar.voice = ix[IX_OFFSET_VOICE_STYLE];
    }
    ui_avatar(&d.avatar, ix);
    /* The screen may be absent. Finish the cue before starting capture. */
    if (BOOT_TALK) {
        int rc = hw_tone(CONFIG_DMIS31_LISTEN_TONE_HZ, CONFIG_DMIS31_LISTEN_TONE_MS);
        if (rc) {
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            audio_stage = "SPEAKER";
            audio_result = rc;
#endif
#ifdef CONFIG_DMIS31_LINK_CHECK
            turn_error = sound_error("SPEAKER", rc);
#endif
            return true;
        }
        if (!running()) return true;
    }
    ui_state(DMI_FACE_LISTENING, 0);
    begin_io();
    bool done = false, first = true;
    unsigned cue = 0;
    k_timeout_t capture_wait = K_MSEC(CONFIG_DMIS31_MIC_POLL_MS);
    int64_t last = k_uptime_get();
    while (running() && link_online()) {
        bool captured = k_msgq_get(&capture, &d.input, capture_wait) == 0;
        capture_wait = K_MSEC(CONFIG_DMIS31_MIC_POLL_MS);
        if (!done && s->face == DMI_FACE_IDLE && k_uptime_get() >= retry->idle_until) {
            mute();
            break;
        }
#ifdef CONFIG_DMIS31_TURN_AUDIO
        /* Drop any in-flight RX block after the endpoint decision. */
        if (atomic_load(&turns.phase) != TURN_RX) captured = false;
#endif
        if (captured) {
            if (first) {
#ifdef CONFIG_BOOTLOADER_MCUBOOT
                if (!boot_is_img_confirmed() && (!running() || boot_write_img_confirmed()))
                    break;
#endif
                first = false;
                /* A new socket alone must never transmit a new utterance. */
                if (!retry->await_speech) {
                    if (!start_turn()) {
                        TRACE_EXIT(CHECK_START, 0);
                        break;
                    }
                    retry->idle_until = idle_deadline();
                }
            }
            unsigned turn = s->turn;
            if ((!done || s->more) && !microphone()) {
                TRACE_EXIT(CHECK_INPUT, 0);
                break;
            }
            if (turn != s->turn) {
                done = false;
                if (!retry->empty_turns) retry->idle_until = idle_deadline();
            }
            if (s->face == DMI_FACE_LISTENING) last = k_uptime_get();
        }
        int64_t now = k_uptime_get();
        if (s->face == DMI_FACE_THINKING &&
            now - last > CONFIG_DMIS31_VOICE_ANSWER_SECONDS * MSEC_PER_SEC) {
            TRACE_EXIT(CHECK_REPLY_TIMEOUT, -ETIMEDOUT);
            break;
        }
        if (s->face == DMI_FACE_SPEAKING && now - last > CONFIG_DMIS31_AUDIO_STALL_MS) {
            TRACE_EXIT(CHECK_PLAY_TIMEOUT, -ETIMEDOUT);
            break;
        }
        if (done) {
#ifdef CONFIG_DMIS31_TURN_AUDIO
            if (atomic_load(&turns.phase) != TURN_QUIET) continue;
#else
            if (k_msgq_num_used_get(&playback) || atomic_get(&draining)) continue;
#endif
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            if (check_audio_active() && !check_audio_next()) { mute(); break; }
#endif
            if (!s->more) { mute(); break; }
            /* Listening time starts after the speaker, even for a long story. */
            retry->idle_until = idle_deadline();
            retry->failures = 0;
            retry->empty_turns = 0;
            retry->delay_ms = CONFIG_DMIS31_FIRST_RETRY_MS;
            ui_clear();
            ui_state(DMI_FACE_LISTENING, 0);
            memset(&d.gate, 0, sizeof d.gate);
#ifdef CONFIG_DMIS31_TURN_AUDIO
            k_msgq_purge(&capture);
            select_direction(TURN_RX);
#endif
            done = false;
            continue;
        }
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
        if (s->playback_window && s->face == DMI_FACE_SPEAKING) {
            bool quiet = atomic_load(&turns.phase) == TURN_QUIET;
            int ack = dmi_voice_progress(s, d.tx, atomic_get(&consumed_frames), quiet);
            if (ack < 0 || (ack && !link_send(d.tx, ack))) {
                TRACE_EXIT(CHECK_GAP, ack);
                break;
            }
        }
#endif
        if (!k_msgq_num_free_get(&playback) || first) continue;
        n = link_read(d.rx, CONFIG_DMIS31_REPLY_POLL_MS);
        if (n == -ESHUTDOWN) s->face = DMI_FACE_ERROR;
        if (n < 0) {
            TRACE_EXIT(CHECK_READ, n);
            break;
        }
        if (!n) continue;
        int action = dmi_voice_receive(s, d.rx, n);
        if (action == DMI_VOICE_IGNORE) continue;
#if CONFIG_DMIS31_NO_SPEECH_RETRIES > 0
        if (action == DMI_VOICE_NO_SPEECH &&
            retry->empty_turns < CONFIG_DMIS31_NO_SPEECH_RETRIES &&
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            !check_audio_active() &&
#endif
            atomic_get(&mode) == CONVERSATION && running() &&
            atomic_load(&turns.phase) == TURN_WAIT && k_uptime_get() < retry->idle_until) {
            ++retry->empty_turns;
            s->face = DMI_FACE_IDLE;
            memset(&d.gate, 0, sizeof d.gate);
            k_msgq_purge(&capture);
            ui_clear();
            ui_state(DMI_FACE_LISTENING, 0);
            select_direction(TURN_REARM);
            continue;
        }
#endif
        if (action == DMI_VOICE_GAP || s->face == DMI_FACE_ERROR) {
            TRACE_EXIT(action == DMI_VOICE_GAP ? CHECK_GAP : CHECK_REJECT, s->rx_error);
            break;
        }
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        if (check_audio_active() && d.rx[3] == DMI_VOICE_TRANSCRIPT) {
            size_t start = DMI_VOICE_HEADER + (s->captions ? 1 : 0);
            if ((size_t)n > start) check_audio_text(false, d.rx + start, n - start);
        }
#endif
        last = k_uptime_get();
        if (action == DMI_VOICE_PLAY) {
            struct reply p = {.pose = {.mood = s->mood, .cue = cue, .remaining = s->remaining}};
            memcpy(p.pcm, d.rx + DMI_VOICE_HEADER, sizeof p.pcm);
            if (n == DMI_VOICE_HEADER + sizeof p.pcm + sizeof p.pose.meta)
                memcpy(p.pose.meta, d.rx + DMI_VOICE_HEADER + sizeof p.pcm, sizeof p.pose.meta);
            if (k_msgq_put(&playback, &p, K_NO_WAIT)) {
                TRACE_EXIT(CHECK_PLAY_QUEUE, -ENOBUFS);
                break;
            }
#ifdef CONFIG_DMIS31_TURN_AUDIO
            /* Only the first TX start waits for the jitter buffer. DONE
             * below wakes the speaker even for a shorter, complete reply. */
            if (atomic_load(&turns.phase) == TURN_WAIT &&
                k_msgq_num_used_get(&playback) >= CONFIG_DMIS31_PLAYBACK_PREROLL)
                select_direction(TURN_TX);
            /* RX is stopped. Drain the next queued wire frame without
             * sleeping on an empty microphone queue. Restore the bounded
             * wait on a full queue, an empty read or an end marker. */
            if (k_msgq_num_free_get(&playback)) capture_wait = K_NO_WAIT;
#endif
#ifdef CONFIG_DMIS31_PLAYBACK_FEEDBACK
        } else if (d.rx[3] == DMI_VOICE_DRAIN) {
            select_direction(TURN_END);
#endif
        } else if (d.rx[3] == DMI_VOICE_DONE) {
            done = true;
#ifdef CONFIG_DMIS31_TURN_AUDIO
            if (!s->drained) select_direction(TURN_END);
#endif
        } else if (d.rx[3] == DMI_VOICE_CAPTION) {
            COUNT(captions);
            /* dmi_voice_receive validates routing, length and frame budget. A
             * TRANSCRIPT is input to routing only, never to the LCD. */
            cue = (cue + 1) % ARRAY_SIZE(d.cues);
            struct speech_cue *line = &d.cues[cue];
            line->len = n - DMI_VOICE_HEADER - 3;
            line->frames = s->remaining;
            line->lesson = s->mode == 1;
            memcpy(line->text, d.rx + DMI_VOICE_HEADER + 3, line->len);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            if (check_audio_active()) check_audio_text(true, line->text, line->len);
#endif
        }
    }
    /* Local capture errors and server rejections require a fresh user action. */
    bool sound_failed = atomic_get(&failure);
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (sound_failed) TRACE_EXIT(CHECK_AUDIO, 0);
    else if (!link_online()) TRACE_EXIT(CHECK_CARRIER, 0);
#endif
    bool stopped = atomic_get(&mode) == MUTED || sound_failed || s->face == DMI_FACE_ERROR;
    end_io();
#ifdef CONFIG_DMIS31_LINK_CHECK
    if (sound_failed) turn_error = sound_error(audio_stage, audio_result);
    else if (s->face == DMI_FACE_ERROR) turn_error = LINK_STATUS("REPLY");
    else turn_error = LINK_STATUS("STREAM");
#endif
    if (stopped && s->face != DMI_FACE_IDLE && s->face != DMI_FACE_ERROR)
        link_send(d.tx, dmi_voice_cancel(s, d.tx));
    return stopped;
}

#ifdef CONFIG_DMIS31_AUTO_UPDATE
/* On a pending test boot, validate the paired service and the local output
 * path. No START, capture thread, transcript or microphone is needed. */
static void confirm_dialogue(void)
{
    if (!provisioned || boot_is_img_confirmed() || !link_online() ||
        atomic_get(&mode) != MUTED || !hw_audio_out()) return;
    struct avatar face = d.profile.face;
    if (!link_open(&d.profile, &d.session, &face)) return;
    int n = link_wait(d.rx, CONFIG_DMIS31_HANDSHAKE_MS);
    bool ok = n >= DMI_VOICE_HEADER && d.rx[3] == DMI_VOICE_HELLO &&
              dmi_voice_receive(&d.session, d.rx, n) == DMI_VOICE_OK && d.session.epoch;
    memset(d.rx, 0, sizeof d.rx);
    if (ok && atomic_get(&mode) == MUTED && !boot_write_img_confirmed()) {
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        /* A signed test uses this authenticated epoch exactly once. A second
         * socket would race the server releasing the paired session. */
        if (boot_is_img_confirmed() && !hw_button_down() && check_audio_arm(d.profile.token)) {
            if (atomic_cas(&mode, MUTED, CONVERSATION)) {
                d.avatar = face;
                audio_result = 0;
                audio_stage = NULL;
                k_sem_give(&run);
                return;
            }
            check_audio_finish(NULL, 0, true);
        }
#endif
    }
    link_close();
    dmi_voice_offline(&d.session);
}

/* The session thread is the only owner of WSS, including the update socket.
 * A real user action wins while waiting and cancels a download in progress. */
static bool idle_update(void)
{
    static int64_t next_poll;
    if (!provisioned) return false;
    int64_t delay = MAX(next_poll - k_uptime_get(),
                        (int64_t)CONFIG_DMIS31_UPDATE_IDLE_S * MSEC_PER_SEC);
    if (k_sem_take(&run, K_MSEC(delay)) == 0) {
        bool requested = atomic_cas(&update_now, 1, 0);
        if (!requested || atomic_get(&mode) != MUTED) return false;
    }
    if (!link_online() || hw_button_down()) return true;
    if (!boot_is_img_confirmed()) {
        confirm_dialogue();
        return true;
    }
    atomic_clear(&update_stop);
    if (!atomic_cas(&mode, MUTED, UPDATE)) return true;
    atomic_set(&current, 1);
    bool ready = dmis31_update(&d.profile, &update_stop);
    if (ready) {
        while (hw_button_down()) k_msleep(CONFIG_DMIS31_CONTROL_POLL_MS);
        sys_reboot(SYS_REBOOT_COLD);
    }
    int poll = CONFIG_DMIS31_UPDATE_POLL_S;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
    if (check_audio_needs_update()) poll = MIN(poll, CONFIG_DMIS31_AUDIO_CHECK_RETRY_POLL_S);
#endif
    next_poll = k_uptime_get() + (int64_t)poll * MSEC_PER_SEC;
    atomic_cas(&mode, UPDATE, MUTED);
    atomic_clear(&current);
    return true;
}
#endif

static void session_task(void *a, void *b, void *c)
{
#ifdef CONFIG_DMIS31_LINK_CHECK
    check_connection();
#endif
#ifdef CONFIG_DMIS31_AUTO_UPDATE
    confirm_dialogue();
#endif
    for (;;) {
#ifdef CONFIG_DMIS31_AUTO_UPDATE
        if (provisioned) {
            if (idle_update()) continue;
        } else
#endif
        {
            k_sem_take(&run, K_FOREVER);
        }
        atomic_set(&current, 1);
#ifdef CONFIG_DMIS31_LINK_CHECK
        if (provisioned) ui_notice(NULL);
        turn_error = NULL;
#endif
#ifdef CONFIG_BOOTLOADER_MCUBOOT
        if (atomic_get(&mode) == UPDATE) {
            ui_state(DMI_FACE_THINKING, 0);
            if (dmis31_update(&d.profile, &update_stop)) {
                while (hw_button_down()) k_msleep(CONFIG_DMIS31_CONTROL_POLL_MS);
                sys_reboot(SYS_REBOOT_COLD);
            }
            ui_state(DMI_FACE_ERROR, 0);
            k_msleep(CONFIG_DMIS31_STATUS_MS);
        }
#endif
        if (atomic_get(&mode) == WAKE_ONLY) wake_only();
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
        if (atomic_get(&mode) == TEACH_WAKE) teach_wake();
#endif
        if (atomic_get(&mode) == PRACTICE) practice_run();
        struct reconnect retry = {.idle_until = idle_deadline(), .delay_ms = CONFIG_DMIS31_FIRST_RETRY_MS};
        while (atomic_get(&mode) == CONVERSATION && provisioned) {
            if (k_uptime_get() >= retry.idle_until) {
                mute();
                break;
            }
            bool online = link_online();
#ifdef CONFIG_DMIS31_LINK_CHECK
            turn_error = NULL;
            const char *status = online ? NULL : link_failure();
            trace_connection(online ? "CONNECT" : status);
            ui_notice(status);
#endif
            if (online) COUNT(attempts);
            ui_state(online ? DMI_FACE_THINKING : DMI_FACE_OFFLINE, 0);
            bool inherited = false;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            inherited = check_audio_active();
#endif
            if (online && (inherited || link_open(&d.profile, &d.session, &d.avatar))) {
                COUNT(connected);
                bool stopped = !running() || conversation(&retry);
                link_close();
                /* Session overrides must never bleed into a local lesson or another household. */
                if (d.session.interaction[IX_OFFSET_VERSION]) ui_avatar(&d.profile.face, NULL);
                dmi_voice_offline(&d.session);
                ui_clear();
                if (stopped) break;
            }
#ifdef CONFIG_DMIS31_AUDIO_CHECK
            if (check_audio_active()) break;
#endif
            /* No attempt is charged while the network has no address. */
            retry.await_speech = true;
            if (!link_online()) {
                retry.failures = 0;
            } else if (online && ++retry.failures > CONFIG_DMIS31_VOICE_RETRIES) {
                break;
            }
            ui_state(DMI_FACE_OFFLINE, 0);
#ifdef CONFIG_DMIS31_LINK_CHECK
            if (online) {
                trace_connection(turn_error ? turn_error : link_failure());
                ui_notice(turn_error ? turn_error : link_failure());
            }
#endif
            int64_t retry_at = MIN(retry.idle_until, k_uptime_get() + retry.delay_ms);
            int64_t left;
            while (running() && (left = retry_at - k_uptime_get()) > 0) {
                if (!online && link_online()) break;
                k_msleep(MIN(left, CONFIG_DMIS31_CONTROL_POLL_MS));
            }
            retry.delay_ms = MIN(retry.delay_ms * 2, CONFIG_DMIS31_MAX_RETRY_MS);
        }
        bool error = atomic_get(&mode) == CONVERSATION;
#ifdef CONFIG_DMIS31_AUDIO_CHECK
        if (check_audio_active()) {
            /* A button or loss of carrier can prevent entering the loop. */
            if (d.session.epoch) {
                link_close();
                dmi_voice_offline(&d.session);
            }
            check_audio_finish(audio_stage, audio_result, atomic_get(&mode) == MUTED);
        }
#endif
#ifdef CONFIG_DMIS31_LINK_CHECK
        if (error && turn_error) trace_connection(turn_error);
        if (provisioned) ui_notice(error ? (turn_error ? turn_error : link_failure()) : NULL);
#endif
        mute();
        bool asleep = IS_ENABLED(CONFIG_DMIS31_LOCAL_WAKE_IDLE) && !atomic_get(&wake_enabled);
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
        if (asleep) memset(&d.learned, 0, sizeof d.learned);
#endif
        ui_state(error ? DMI_FACE_ERROR : asleep ? DMI_FACE_SLEEPING : DMI_FACE_IDLE, 0);
        atomic_set(&current, 0);
        if (atomic_get(&wake_enabled) && atomic_cas(&mode, MUTED, WAKE_ONLY))
            k_sem_give(&run);
    }
}

int main(void)
{
    k_msgq_init(&capture, (char *)d.rec, sizeof d.input, INPUT_DEPTH);
    k_msgq_init(&playback, (char *)d.play, sizeof d.play[0], OUTPUT_DEPTH);
#ifdef CONFIG_BOOTLOADER_MCUBOOT
    /* A trial cannot mark itself healthy just because the C runtime started. */
    if (!boot_is_img_confirmed()) trial_end = k_uptime_get() + CONFIG_DMIS31_TRIAL_TIMEOUT_MS;
#endif
    hw_init(board_button);
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    /* The edge listener already applies a noise gate. Avoid a second
     * FFT on every 10 ms block while servicing the display and Opus. */
    hw_noise_filter(0);
#endif
#ifdef CONFIG_DMIS31_FIELD_BUS
    if (field_bus_init()) printk("Field bus unavailable\n");
#endif
    provisioned = link_prepare(&d.profile);
    if (!provisioned)
        d.profile = (struct robot_profile){.face.idle = CONFIG_DMIS31_OFFLINE_IDLE,
                                         .volume = CONFIG_DMIS31_OFFLINE_VOLUME};
    practice_locale(d.profile.language);
    hw_volume(d.profile.volume);
    ui_state(provisioned ? DMI_FACE_IDLE : DMI_FACE_OFFLINE, 0);
#if defined(CONFIG_DMIS31_USB_CLOCK) || CONFIG_DMIS31_SIGNED_CLOCK_OFFSET
    if (!provisioned) ui_notice(link_boot_error());
#endif
    bool screen = ui_init(&d.profile) == 0;
    if (!screen && (!BOOT_TALK || IS_ENABLED(CONFIG_DMIS31_AUTO_UPDATE))) {
#ifdef CONFIG_BOOTLOADER_MCUBOOT
        if (trial_end) sys_reboot(SYS_REBOOT_COLD);
#endif
        return -ENODEV;
    }
    if (BOOT_TALK && provisioned) {
        int ready = hw_tone(CONFIG_DMIS31_BOOT_TONE_HZ, CONFIG_DMIS31_BOOT_TONE_MS);
#ifdef CONFIG_DMIS31_AUTO_UPDATE
        if (ready && trial_end) sys_reboot(SYS_REBOOT_COLD);
#else
        ARG_UNUSED(ready);
#endif
    }
#ifdef CONFIG_DMIS31_LOCAL_WAKE_IDLE
    if (provisioned && hw_audio_out() && atomic_cas(&mode, MUTED, WAKE_ONLY)) {
        atomic_set(&wake_enabled, 1);
        k_sem_give(&run);
    }
    k_thread_priority_set(k_current_get(), 11);
#endif
    k_thread_create(&sound, audio_stack, K_THREAD_STACK_SIZEOF(audio_stack),
                    io_task, NULL, NULL, NULL, CONFIG_DMIS31_AUDIO_THREAD_PRIORITY, 0, K_NO_WAIT);
    k_thread_create(&network, network_stack, K_THREAD_STACK_SIZEOF(network_stack),
                    session_task, NULL, NULL, NULL, CONFIG_DMIS31_SESSION_THREAD_PRIORITY, 0, K_NO_WAIT);
    for (;;) {
#ifdef CONFIG_BOOTLOADER_MCUBOOT
        if (trial_end && k_uptime_get() >= trial_end && !hw_button_down()) {
            if (!boot_is_img_confirmed()) sys_reboot(SYS_REBOOT_COLD);
            trial_end = 0;
        }
#endif
        if (screen) ui_sync();
        report_counters();
        k_sleep(K_MSEC(CONFIG_DMIS31_UI_POLL_MS));
    }
}
