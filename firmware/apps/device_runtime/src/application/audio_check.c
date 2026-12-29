/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/clock.h>
#include <zephyr/app_version.h>
#include <psa/crypto.h>
#include "audio_check.h"

struct check_clip {
    const int16_t *data;
    size_t samples;
    const char *const *input;
    const char *const *output;
};
#include "audio_check.g.h"

static struct {
    atomic_t active, cancelled, turn, rendered, changes, captions;
    atomic_t poses, face_ms, caption_ms;
    unsigned mic, signal, played, samples, late;
    unsigned empty, longest, mask[2];
    unsigned matches[2];
    bool matched[2], retry;
    size_t offset;
    int64_t deadline;
} check;

static struct {
    unsigned first, err, peer, sent, attempts, ends, high, write_ms, ack_ms;
    unsigned voiced, quiet, peak, clean, clipped;
} stream;

/* Each mask has one bit per signed clip. The RX thread owns the first
 * four. The session thread owns VAD and delivery. No PCM is kept here. */
#ifdef CHECK_PERIOD
#include "acoustic_gate.h"
static struct acoustic_gate gate;
static struct {
    unsigned rx, varied, marker, captured, evaluated, onset, sent;
    unsigned last_loud, last_peak;
} progress;

static unsigned turn_bit(void)
{
    unsigned turn = atomic_get(&check.turn);
    return turn < ARRAY_SIZE(clips) ? 1U << turn : 0;
}
#define CHECK_RECORD "v5"
#define CHECK_COUNTERS (38 + 12)
#else
#define CHECK_RECORD "v4"
#define CHECK_COUNTERS 38
#endif
/* Header + comma-prefixed, at most seven-digit unsigned counters + CRLF. */
static char report[sizeof("X-DMI-Audio-Check: " CHECK_RECORD "\r\n") + CHECK_COUNTERS * 8];

void check_audio_exit(enum check_exit cause, int err, unsigned peer)
{
    if (!check_audio_active() || stream.first) return;
    stream.first = cause;
    stream.err = err < 0 ? 0U - (unsigned)err : (unsigned)err;
    stream.peer = peer;
}

void check_audio_write(unsigned elapsed)
{
    if (check_audio_active() && elapsed > stream.write_ms) stream.write_ms = elapsed;
}

void check_audio_ack(unsigned elapsed)
{
    if (check_audio_active() && elapsed > stream.ack_ms) stream.ack_ms = elapsed;
}

void check_audio_sent(unsigned frames)
{
    if (!check_audio_active()) return;
    stream.sent += frames;
#ifdef CHECK_PERIOD
    if (frames) progress.sent |= turn_bit();
#endif
}

void check_audio_onset(const int16_t *pcm, size_t samples, unsigned loud, bool opened)
{
#ifdef CHECK_PERIOD
    if (!check_audio_active()) return;
    progress.evaluated |= turn_bit();
    if (opened) progress.onset |= turn_bit();
    if (loud > progress.last_loud) progress.last_loud = loud;
    for (size_t i = 0; i < samples; ++i) {
        unsigned level = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (level > progress.last_peak) progress.last_peak = level;
    }
#else
    (void)pcm; (void)samples; (void)loud; (void)opened;
#endif
}

void check_audio_input(unsigned queued, unsigned voiced, unsigned quiet,
                       const int16_t *pcm, size_t samples)
{
    if (!check_audio_active()) return;
#if CONFIG_DMIS31_UPLINK_FRAMES <= 1
    check_audio_sent(1);
#endif
    if (queued > stream.high) stream.high = queued;
    stream.voiced = voiced;
    stream.quiet = quiet;
    for (size_t i = 0; i < samples; ++i) {
        unsigned level = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (level > stream.clean) stream.clean = level;
    }
}

void check_audio_end(bool sent)
{
    if (!check_audio_active()) return;
    ++stream.attempts;
    if (sent) ++stream.ends;
}

bool check_audio_active(void)
{
    return atomic_get(&check.active) != 0;
}

void check_audio_cancel(void)
{
    atomic_set(&check.cancelled, 1);
}

static bool echo_stop(void)
{
    return atomic_get(&check.cancelled) || check_audio_expired();
}

bool check_audio_expired(void)
{
    return check_audio_active() && k_uptime_get() >= check.deadline;
}

bool check_audio_arm(const char *token)
{
    static bool used;
    struct timespec now;
    uint8_t bound[sizeof(check_target) + sizeof(CHECK_VERSION) - 1];
    uint8_t digest[sizeof(check_target)];
    size_t size;

    if (used || !token || !*token || strcmp(CHECK_VERSION, APP_VERSION_STRING) ||
        sys_clock_gettime(SYS_CLOCK_REALTIME, &now) ||
        now.tv_sec < CHECK_START || now.tv_sec >= CHECK_END ||
        psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)token, strlen(token),
                         bound, sizeof(check_target), &size) != PSA_SUCCESS ||
        size != sizeof(check_target)) return false;
    memcpy(bound + size, CHECK_VERSION, sizeof(CHECK_VERSION) - 1);
    if (psa_hash_compute(PSA_ALG_SHA_256, bound, sizeof(bound), digest, sizeof(digest),
                         &size) != PSA_SUCCESS || size != sizeof(digest) ||
        memcmp(digest, check_target, size)) return false;

    used = true;
    check.deadline = k_uptime_get() + MIN(CHECK_END - now.tv_sec,
        (int64_t)CONFIG_DMIS31_AUDIO_CHECK_SECONDS) * MSEC_PER_SEC;
    atomic_set(&check.active, 1);
    return true;
}

/* Both checks run on real RX periods. Withhold input before the acoustic
 * marker. Pad the endpoint with silence, including after cancellation. */
bool check_audio_capture(int16_t *out, const int16_t *mic, size_t samples)
{
    memset(out, 0, samples * sizeof(*out));
    unsigned index = atomic_get(&check.turn);
    if (!check_audio_active() || index >= ARRAY_SIZE(clips) || echo_stop()) return true;
    ++check.mic;
    bool varied = false;
    for (size_t i = 0; i < samples; ++i) {
        varied |= mic[i] != mic[0];
        unsigned level = mic[i] < 0 ? -mic[i] : mic[i];
        if (level > stream.peak) stream.peak = level;
        if (mic[i] == INT16_MIN || mic[i] == INT16_MAX) ++stream.clipped;
    }
    if (varied) ++check.signal;
    const struct check_clip *clip = &clips[index];
    if (check.offset < clip->samples) {
        size_t n = MIN(samples, clip->samples - check.offset);
#ifdef CHECK_PERIOD
        unsigned bit = 1U << index;
        progress.rx |= bit;
        if (varied) progress.varied |= bit;
        if (samples != CHECK_PERIOD) return false;
        bool ready = acoustic_ready(&gate, index, mic);
        if (gate.gain) progress.marker |= bit;
        if (!ready) return false;
        progress.captured |= bit;
        acoustic_copy(&gate, out, mic, n);
#else
        memcpy(out, clip->data + check.offset, n * sizeof(*out));
#endif
        check.offset += n;
    }
    return true;
}

void check_audio_played(void)
{
    if (check_audio_active()) ++check.played;
}

void check_audio_drained(unsigned samples, unsigned late, unsigned empty, unsigned longest)
{
    if (!check_audio_active()) return;
    check.samples += samples;
    check.late += late;
    check.empty += empty;
    if (check.longest < longest) check.longest = longest;
}

static uint8_t fold(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static bool word_byte(uint8_t c)
{
    return c >= 128 || (c >= '0' && c <= '9') || (fold(c) >= 'a' && fold(c) <= 'z');
}

/* Count whole fixture terms, never retain received bytes. A match means
 * presence in this turn, not an assessment of the whole answer. */
void check_audio_text(bool reply, const uint8_t *text, size_t n)
{
    unsigned turn = atomic_get(&check.turn);
    if (!check_audio_active() || turn >= ARRAY_SIZE(clips) || check.matched[reply]) return;
    const char *const *p = reply ? clips[turn].output : clips[turn].input;
    for (; p && *p; ++p) {
        size_t len = strlen(*p);
        for (size_t i = 0; i + len <= n; ++i) {
            if ((i && word_byte(text[i - 1])) ||
                (i + len < n && word_byte(text[i + len]))) continue;
            size_t j = 0;
            while (j < len && fold(text[i + j]) == fold((*p)[j])) ++j;
            if (j != len) continue;
            check.matched[reply] = true;
            ++check.matches[reply];
            check.mask[reply] |= 1u << turn;
            return;
        }
    }
}

void check_audio_rendered(unsigned mouth, unsigned pose, bool caption,
                          unsigned face_ms, unsigned caption_ms)
{
    static unsigned previous, previous_pose;
    if (!check_audio_active()) return;
    if (atomic_inc(&check.rendered)) {
        if (previous != mouth) atomic_inc(&check.changes);
        if (previous_pose != pose) atomic_inc(&check.poses);
    }
    previous = mouth;
    previous_pose = pose;
    if (face_ms > (unsigned)atomic_get(&check.face_ms)) atomic_set(&check.face_ms, face_ms);
    if (caption) {
        atomic_inc(&check.captions);
        if (caption_ms > (unsigned)atomic_get(&check.caption_ms))
            atomic_set(&check.caption_ms, caption_ms);
    }
}

/* Called after TURN_QUIET only. The capture thread has left RX. */
bool check_audio_next(void)
{
#ifdef CHECK_PERIOD
    /* Retain the last clip's measurements through the final drain. */
    if ((unsigned)atomic_get(&check.turn) + 1 < ARRAY_SIZE(clips)) {
        memset(&gate, 0, sizeof(gate));
        progress.last_peak = progress.last_loud = 0;
    }
#endif
    check.offset = 0;
    memset(check.matched, 0, sizeof(check.matched));
    return (unsigned)atomic_inc(&check.turn) + 1 < ARRAY_SIZE(clips);
}

void check_audio_finish(const char *stage, int error, bool cancelled)
{
    static const char *const stages[] = {
        "MIC INIT", "I2S DROP", "I2S PRIME", "I2S START", "I2S CLOCK",
        "CODEC", "WARM RX", "MIC RX", "MIC QUEUE", "PLAY", "SPEAKER",
    };
    unsigned phase = 0;
    for (unsigned i = 0; error && stage && i < ARRAY_SIZE(stages); ++i)
        if (!strcmp(stage, stages[i])) phase = i + 1;
    unsigned turns = atomic_get(&check.turn);
    unsigned reason = check_audio_expired() ? 2 : cancelled && turns < ARRAY_SIZE(clips) ? 1 :
                      error ? 3 : turns < ARRAY_SIZE(clips) ? 4 : 0;
    unsigned echo = 0;
    int rc = (reason == 1 || reason == 2 || echo_stop()) ?
             -ECANCELED : hw_check_echo(&echo, echo_stop);
    atomic_clear(&check.active);
    check.retry = reason != 1 && (reason || rc || !echo || !check.signal || !check.samples || check.late ||
        !atomic_get(&check.changes) || !atomic_get(&check.captions) ||
        atomic_get(&check.face_ms) >= CONFIG_DMIS31_AUDIO_CHECK_DISPLAY_MS ||
        atomic_get(&check.caption_ms) >= CONFIG_DMIS31_AUDIO_CHECK_DISPLAY_MS ||
        (CHECK_POSE_CHANGE && !atomic_get(&check.poses)) ||
        (clips[0].input && (check.matches[0] < turns || check.matches[1] < turns)));
    int n = snprintk(report, sizeof(report),
        "X-DMI-Audio-Check: " CHECK_RECORD ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u"
        ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u"
#ifdef CHECK_PERIOD
        ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u"
#endif
        "\r\n",
        reason, phase, error < 0 ? 0U - (unsigned)error : (unsigned)error,
        check.mic, check.signal, check.played, check.samples, check.late,
        (unsigned)atomic_get(&check.rendered), (unsigned)atomic_get(&check.changes),
        (unsigned)atomic_get(&check.captions), turns, echo, rc < 0 ? 0U - (unsigned)rc : 0U,
        (unsigned)atomic_get(&check.caption_ms), (unsigned)atomic_get(&check.face_ms),
        check.matches[0], check.matches[1], (unsigned)atomic_get(&check.poses),
        stream.first, stream.err, stream.peer, stream.sent, stream.attempts, stream.ends,
        stream.high, stream.write_ms, stream.voiced, stream.quiet, stream.peak, stream.clean,
        stream.clipped, check.empty, check.late - check.empty, check.longest,
        stream.ack_ms, check.mask[0], check.mask[1]
#ifdef CHECK_PERIOD
        , progress.rx, progress.varied, progress.marker, progress.captured,
        progress.evaluated, progress.onset, progress.sent, gate.best_prefix,
        (unsigned)marker_notes, progress.last_loud, (unsigned)CONFIG_DMIS31_VAD_VOICED,
        progress.last_peak
#endif
        );
    if (n <= 0 || (size_t)n >= sizeof(report)) report[0] = 0;
}

const char *check_audio_receipt(void)
{
    struct timespec now;
    if (!report[0] || sys_clock_gettime(SYS_CLOCK_REALTIME, &now) ||
        now.tv_sec < CHECK_START || now.tv_sec >= CHECK_END) return NULL;
    return report;
}

bool check_audio_needs_update(void)
{
    return check.retry && check_audio_receipt() != NULL;
}
