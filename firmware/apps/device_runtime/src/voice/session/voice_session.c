#include "voice_session.h"
#include <errno.h>
#include <string.h>

/* Native tests without the application Kconfig use its generated defaults.
 * Physical builds must supply the policy from the selected board profile. */
#if !defined(CONFIG_DMIS31_VAD_LEVEL) && (!defined(__ZEPHYR__) || defined(CONFIG_ARCH_POSIX))
#include "voice_defaults.g.h"
#endif
_Static_assert(CONFIG_DMIS31_VAD_VOICED <= DMI_VOICE_PREROLL &&
               CONFIG_DMIS31_VAD_BARGE_VOICED <= DMI_VOICE_PREROLL,
               "Speech onset must fit the preserved input");
_Static_assert(CONFIG_DMIS31_VAD_NO_SPEECH <= DMI_VOICE_LIMIT &&
               CONFIG_DMIS31_VAD_NO_SPEECH >= CONFIG_DMIS31_VAD_VOICED &&
               CONFIG_DMIS31_VAD_VOICED + CONFIG_DMIS31_VAD_QUIET <= DMI_VOICE_LIMIT,
               "Endpoint policy exceeds the voice protocol");

static bool voiced(unsigned sum)
{
    return sum > CONFIG_DMIS31_VAD_LEVEL * DMI_VOICE_SAMPLES;
}

// Wire magic and version are shared with already provisioned devices.
static const uint8_t voice_prefix[] = {'R', '1', 1};

static void put32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(v >> (24 - 8 * i));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// The display library expects complete UTF-8 characters in a NUL-terminated label.
static bool display_text(const uint8_t *p, size_t length)
{
    const uint8_t *end = p + length;
    bool visible = false;
    while (p < end) {
        uint8_t lead = *p++;
        if (!lead) return false;
        if (lead > ' ') visible = true;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        unsigned extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if ((size_t)(end - p) < extra) return false;
        // Exclude overlong sequences, surrogate codes and values above U+10FFFF.
        if ((lead == 0xe0 && *p < 0xa0) || (lead == 0xed && *p >= 0xa0) ||
            (lead == 0xf0 && *p < 0x90) || (lead == 0xf4 && *p >= 0x90))
            return false;
        for (unsigned i = 0; i < extra; i++)
            if ((*p++ & 0xc0) != 0x80) return false;
    }
    return visible;
}

static int packet(dmi_voice_session_t *s, uint8_t *out, uint8_t kind)
{
    memcpy(out, voice_prefix, sizeof voice_prefix);
    out[3] = kind;
    memcpy(out + 4, s->id, 16);
    put32(out + 20, s->epoch);
    put32(out + 24, s->turn);
    put32(out + 28, s->tx++);
    return DMI_VOICE_HEADER;
}

void dmi_voice_init(dmi_voice_session_t *s, const unsigned char id[16])
{
    memset(s, 0, sizeof(*s));
    memcpy(s->id, id, 16);
    s->face = DMI_FACE_OFFLINE;
}

void dmi_voice_offline(dmi_voice_session_t *s)
{
    memset(s, 0, sizeof(*s));
    s->face = DMI_FACE_OFFLINE;
}

int dmi_voice_start(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language)
{
    if (s->face != DMI_FACE_IDLE || !s->epoch || s->turn == UINT32_MAX || mode > 2 || language > 1)
        return 0;
    ++s->turn;
    s->tx = s->rx = s->frames = s->quiet = s->voiced = s->mood = 0;
    s->replied = s->heard = s->routed = s->extended = s->more = s->lcd = false;
    s->mode = mode;
    s->language = language;
    s->captions = false;
    s->delivered = s->acknowledged = 0;
    s->rx_error = 0;
    s->draining = s->drained = s->awaiting_cue = false;
    s->remaining = 0;
    s->face = DMI_FACE_LISTENING;
    out[DMI_VOICE_HEADER] = mode;
    out[DMI_VOICE_HEADER + 1] = language;
    return packet(s, out, DMI_VOICE_START) + 2;
}

int dmi_voice_start_routed(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language)
{
    int n = dmi_voice_start(s, out, mode, language);
    if (!n)
        return 0;
    s->routed = true;
    out[n] = 1;
    return n + 1;
}

int dmi_voice_start_extended(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language)
{
    int n = dmi_voice_start_routed(s, out, mode, language);
    if (n) {
        out[n - 1] = 3;
        s->extended = true;
    }
    return n;
}

int dmi_voice_start_lcd(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language, uint8_t voice, uint8_t speed)
{
    if (voice >= IX_VOICES || speed >= IX_SPEED_COUNT)
        return 0;
    int n = dmi_voice_start_extended(s, out, mode, language);
    if (!n)
        return 0;
    out[n - 1] = 7;
    out[n] = voice;
    out[n + 1] = speed;
    s->lcd = true;
    return n + 2;
}

int dmi_voice_start_captions(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language, uint8_t voice, uint8_t speed)
{
    int n = dmi_voice_start_lcd(s, out, mode, language, voice, speed);
    if (n) {
        out[DMI_VOICE_HEADER + 2] = s->playback_window ? 47 : 15;
        s->captions = true;
        if (s->interaction[IX_OFFSET_VERSION]) {
            memcpy(out + n, s->interaction + IX_OFFSET_REVISION, 4);
            n += 4;
        }
    }
    return n;
}

int dmi_voice_progress(dmi_voice_session_t *s, uint8_t *out, uint32_t consumed, bool quiet)
{
    if (!s->playback_window || !s->captions || s->drained || s->face != DMI_FACE_SPEAKING)
        return 0;
    bool final = s->draining && quiet;
    if (consumed < s->acknowledged || consumed > s->delivered || (final && consumed != s->delivered))
        return -1;
    /* Free credit before the queue empties, including across sentence boundaries. */
    unsigned interval = s->playback_window / 2U;
#ifdef CONFIG_DMIS31_PLAYBACK_ACK_FRAMES
    if (interval > CONFIG_DMIS31_PLAYBACK_ACK_FRAMES)
        interval = CONFIG_DMIS31_PLAYBACK_ACK_FRAMES;
#endif
    if (!final && consumed - s->acknowledged < interval)
        return 0;
    s->acknowledged = consumed;
    s->drained = final;
    put32(out + DMI_VOICE_HEADER, consumed);
    return packet(s, out, final ? DMI_VOICE_DRAINED : DMI_VOICE_PROGRESS) + 4;
}

bool dmi_voice_cancel_ack(const dmi_voice_session_t *s, const uint8_t *in, size_t n)
{
    return s->extended && s->epoch && s->face == DMI_FACE_IDLE &&
           n == DMI_VOICE_HEADER && !memcmp(in, voice_prefix, sizeof voice_prefix) && in[3] == DMI_VOICE_CANCELLED &&
           !memcmp(in + 4, s->id, 16) && get32(in + 20) == s->epoch &&
           get32(in + 24) == s->turn && get32(in + 28) >= s->rx;
}

bool dmi_voice_onset(dmi_voice_interrupt_t *gate, const int16_t *samples)
{
    unsigned energy = 0;
    for (unsigned i = 0; i < DMI_VOICE_SAMPLES; ++i) {
        int v = samples[i];
        energy += (unsigned)(v < 0 ? -v : v);
    }
    memcpy(gate->input[gate->count++ % DMI_VOICE_PREROLL], samples, sizeof gate->input[0]);
    gate->loud = voiced(energy) ? gate->loud + 1 : 0;
    return gate->loud >= CONFIG_DMIS31_VAD_VOICED;
}

// Stereo energy gate after edge_clean() has subtracted the playback reference.
bool dmi_voice_interrupted(dmi_voice_interrupt_t *gate, const int16_t *mic, const int16_t *output)
{
    unsigned at = gate->count % DMI_VOICE_PREROLL;
    unsigned in = 0, out = 0;
    for (int i = 0; i < DMI_VOICE_SAMPLES; ++i) {
        int a = mic[2 * i], b = output[2 * i];
        gate->input[at][i] = (int16_t)a;
        in += a < 0 ? -a : a;
        out += b < 0 ? -b : b;
    }
    gate->output[at] = out / DMI_VOICE_SAMPLES;
    unsigned peak = 0;
    for (int i = 0; i < DMI_VOICE_PREROLL; ++i)
        if (gate->output[i] > peak)
            peak = gate->output[i];
    ++gate->count;
    if (gate->count >= CONFIG_DMIS31_VAD_BARGE_GUARD &&
        in / DMI_VOICE_SAMPLES > CONFIG_DMIS31_VAD_BARGE_LEVEL + peak)
        ++gate->loud;
    else
        gate->loud = 0;
    return gate->loud >= CONFIG_DMIS31_VAD_BARGE_VOICED;
}

int dmi_voice_capture(dmi_voice_session_t *s, uint8_t *out, const int16_t *samples)
{
    if (s->face != DMI_FACE_LISTENING || s->frames >= DMI_VOICE_LIMIT)
        return 0;
    uint32_t sum = 0;
    for (unsigned i = 0; i < DMI_VOICE_SAMPLES; i++) {
        int v = samples[i];
        sum += (unsigned)(v < 0 ? -v : v);
        out[DMI_VOICE_HEADER + 2 * i] = (uint8_t)v;
        out[DMI_VOICE_HEADER + 2 * i + 1] = (uint8_t)((uint16_t)v >> 8);
    }
    ++s->frames;
    if (voiced(sum)) {
        ++s->voiced;
        s->quiet = 0;
    } else
        ++s->quiet;
    return packet(s, out, DMI_VOICE_AUDIO) + DMI_AUDIO_FRAME_BYTES;
}

bool dmi_voice_endpoint(const dmi_voice_session_t *s)
{
    return s->frames >= DMI_VOICE_LIMIT ||
           (s->voiced >= CONFIG_DMIS31_VAD_VOICED ? s->quiet >= CONFIG_DMIS31_VAD_QUIET :
            s->frames >= CONFIG_DMIS31_VAD_NO_SPEECH);
}

int dmi_voice_end(dmi_voice_session_t *s, uint8_t *out)
{
    if (s->face != DMI_FACE_LISTENING || !s->frames)
        return 0;
    s->face = DMI_FACE_THINKING;
    return packet(s, out, DMI_VOICE_END);
}

int dmi_voice_cancel(dmi_voice_session_t *s, uint8_t *out)
{
    if (!s->epoch || s->face == DMI_FACE_IDLE)
        return 0;
    s->face = DMI_FACE_IDLE;
    s->mood = 0;
    return packet(s, out, DMI_VOICE_CANCEL);
}

static int reject_frame(dmi_voice_session_t *s, int error)
{
    if (!s->rx_error) s->rx_error = error;
    s->face = DMI_FACE_ERROR;
    return DMI_VOICE_GAP;
}

static int gap(dmi_voice_session_t *s)
{
    return reject_frame(s, EPROTO);
}

int dmi_voice_receive(dmi_voice_session_t *s, const uint8_t *in, size_t n)
{
    if (n < DMI_VOICE_HEADER || n > DMI_VOICE_MAX || memcmp(in, voice_prefix, sizeof voice_prefix) != 0)
        return gap(s);
    if (memcmp(s->id, in + 4, 16) != 0)
        return DMI_VOICE_IGNORE;
    uint32_t epoch = get32(in + 20), turn = get32(in + 24), seq = get32(in + 28);
    if (in[3] == DMI_VOICE_HELLO && !s->epoch && epoch && !turn && !seq) {
        if (n != DMI_VOICE_HEADER) {
            if (!s->requested_ix || n != DMI_VOICE_HEADER + IX_HELLO_BYTES) return gap(s);
            const uint8_t *ix = in + DMI_VOICE_HEADER;
            unsigned hold = ix[IX_OFFSET_HOLD_TICKS] * IX_TICK_MS;
            unsigned tempo = ix[IX_OFFSET_TEMPO_TICKS] * IX_TICK_MS;
            unsigned blink = ix[IX_OFFSET_BLINK_TICKS] * IX_BLINK_UNIT_MS;
            unsigned duration = ix[IX_OFFSET_BLINK_DURATION] * IX_TICK_MS;
            if (ix[IX_OFFSET_VERSION] != IX_VERSION || ix[IX_OFFSET_POSES] != IX_COUNT ||
                ix[IX_OFFSET_FACE_MODE] >= IX_MODES || !ix[IX_OFFSET_IDLE_POSE] ||
                ix[IX_OFFSET_IDLE_POSE] > IX_COUNT || ix[IX_OFFSET_EYE_TINT] >= IX_TINTS ||
                ix[IX_OFFSET_TEMPERAMENT] >= IX_STYLES || ix[IX_OFFSET_VOICE_STYLE] > IX_VOICES ||
                ix[IX_OFFSET_SUBTITLES] > IX_SPEAKER_AI || ix[IX_OFFSET_FONT] > IX_FONT_LARGE ||
                ix[IX_OFFSET_GAIN] > IX_MOUTH_GAIN_MAX || ix[IX_OFFSET_SPEED] > IX_SPEED_COUNT ||
                ix[IX_OFFSET_REACTION] > 1 || ix[IX_OFFSET_GAZE] > 1 ||
                hold < IX_HOLD_MS_MIN || hold > IX_HOLD_MS_MAX ||
                tempo < IX_ANIMATION_MS_MIN || tempo > IX_ANIMATION_MS_MAX ||
                blink < IX_BLINK_MS_MIN || blink > IX_BLINK_MS_MAX ||
                duration < IX_BLINK_DURATION_MS_MIN || duration > IX_BLINK_DURATION_MS_MAX)
                return gap(s);
            memcpy(s->interaction, ix, IX_HELLO_BYTES);
        }
        s->epoch = epoch;
        s->face = DMI_FACE_IDLE;
        return DMI_VOICE_OK;
    }
    if (!s->epoch || epoch != s->epoch || turn != s->turn || seq < s->rx ||
        s->face == DMI_FACE_ERROR)
        return DMI_VOICE_IGNORE;
    /* A matching session can expire between turns, after DONE. */
    if (in[3] == DMI_VOICE_ERROR) {
        static const char empty[] = "NO_SPEECH";
        bool before_reply = s->turn && s->extended && s->captions &&
            s->face == DMI_FACE_THINKING && !s->rx && !seq;
        /* Default closed. Only the active user's bounded retry policy
         * can rearm capture, and only before the first response packet. */
        s->face = DMI_FACE_ERROR;
        if (before_reply && n == DMI_VOICE_HEADER + sizeof(empty) - 1 &&
            !memcmp(in + DMI_VOICE_HEADER, empty, sizeof(empty) - 1))
            return DMI_VOICE_NO_SPEECH;
        return DMI_VOICE_OK;
    }
    if (s->face == DMI_FACE_IDLE)
        return DMI_VOICE_IGNORE;
    if (seq != s->rx)
        return reject_frame(s, EILSEQ);
    if (s->face == DMI_FACE_LISTENING)
        return gap(s);
    if (s->draining && in[3] != DMI_VOICE_DONE)
        return gap(s);
    ++s->rx;
    switch (in[3]) {
    case DMI_VOICE_TRANSCRIPT:
        if (seq || n <= DMI_VOICE_HEADER)
            return gap(s);
        if (s->captions) {
            if (n < DMI_VOICE_HEADER + 2 || in[DMI_VOICE_HEADER] > 2 ||
                !display_text(in + DMI_VOICE_HEADER + 1, n - DMI_VOICE_HEADER - 1))
                return gap(s);
            s->mode = in[DMI_VOICE_HEADER];
        }
        break;
    case DMI_VOICE_REPLY:
        if (seq != 1 || n <= DMI_VOICE_HEADER + 1 || in[DMI_VOICE_HEADER] > 3)
            return gap(s);
        s->mood = in[DMI_VOICE_HEADER];
        s->replied = true;
        break;
    case DMI_VOICE_APPEND:
        /* The text may lead playback. Only timed cues may touch the display. */
        if (!s->playback_window) return reject_frame(s, ENOTSUP);
        if (!s->captions || !s->heard || s->remaining || s->awaiting_cue ||
            !display_text(in + DMI_VOICE_HEADER, n - DMI_VOICE_HEADER))
            return gap(s);
        s->awaiting_cue = true;
        break;
    case DMI_VOICE_CAPTION:
        if (!s->captions || !s->replied || s->remaining || n <= DMI_VOICE_HEADER + 3 ||
            in[DMI_VOICE_HEADER] != s->mode || !display_text(in + DMI_VOICE_HEADER + 3, n - DMI_VOICE_HEADER - 3))
            return reject_frame(s, EBADMSG);
        s->awaiting_cue = false;
        s->remaining = (uint16_t)in[DMI_VOICE_HEADER + 1] * 256 + in[DMI_VOICE_HEADER + 2];
        if (!s->remaining || s->remaining > IX_MAX_CUE_FRAMES)
            return reject_frame(s, ERANGE);
        break;
    case DMI_VOICE_PCM:
        if (!s->replied || (s->captions && !s->remaining))
            return reject_frame(s, ENODATA);
        if (s->lcd && n == DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES + IX_POSE_BYTES) {
            const uint8_t *meta = in + DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES;
            if (!meta[0] || meta[0] > (s->interaction[IX_OFFSET_VERSION] ? IX_COUNT : IX_LEGACY))
                return reject_frame(s, EINVAL);
            for (unsigned i = 0; i < IX_POSE_FLOATS; ++i) {
                float v;
                memcpy(&v, meta + 1 + i * 4, sizeof v);
                if (!(v >= -IX_POSE_BOUND && v <= IX_POSE_BOUND))
                    return reject_frame(s, EDOM);
            }
        } else if (n != DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES)
            return reject_frame(s, EMSGSIZE);
        if (s->captions && s->playback_window &&
            (s->delivered == UINT32_MAX || s->delivered - s->acknowledged >= s->playback_window))
            return reject_frame(s, EOVERFLOW);
        ++s->delivered;
        if (s->captions) --s->remaining;
        s->heard = true;
        s->face = DMI_FACE_SPEAKING;
        return DMI_VOICE_PLAY;
    case DMI_VOICE_DRAIN:
        if (!s->captions || !s->playback_window || !s->heard || s->remaining || s->awaiting_cue ||
            n != DMI_VOICE_HEADER + 4 || get32(in + DMI_VOICE_HEADER) != s->delivered)
            return reject_frame(s, EIO);
        s->draining = true;
        break;
    case DMI_VOICE_DONE:
        if (s->captions && s->playback_window && !s->drained)
            return reject_frame(s, EBUSY);
        if (s->remaining || !s->heard || n != (size_t)(DMI_VOICE_HEADER + (s->extended ? 3 : s->routed ? 2 : 0)))
            return gap(s);
        if (s->extended) {
            if (in[DMI_VOICE_HEADER + 2] > 1)
                return gap(s);
            s->more = in[DMI_VOICE_HEADER + 2] != 0;
        }
        if (s->routed) {
            uint8_t mode = in[DMI_VOICE_HEADER], language = in[DMI_VOICE_HEADER + 1];
            if (mode > 2 || language > 1 || (mode == 1 && !language) ||
                (s->captions && s->mode != mode))
                return gap(s);
            s->mode = mode;
            s->language = language;
        }
        s->face = DMI_FACE_IDLE;
        s->mood = 0;
        break;
    default:
        return gap(s);
    }
    return DMI_VOICE_OK;
}
