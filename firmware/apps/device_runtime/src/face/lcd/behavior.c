// Deterministic, allocation-free behavior. Time is the LVGL millisecond clock.
#include "dmi_face.h"
#include "interaction.g.h"
#include <string.h>

static int wave(uint32_t t, unsigned period, int range)
{
    unsigned x = t % period;
    unsigned half = period / 2;
    if (x > half)
        x = period - x;
    // Smoothstep has zero velocity at a change of direction.
    int u = (int)(x * 256 / half);
    int smooth = u * u * (768 - 2 * u) / 65536;
    return (smooth - 128) * range / 128;
}

static int glance(uint32_t t)
{
    t %= 8800;
    if (t < 1600 || t >= 6000)
        return 0;
    int sign = t < 4400 ? 1 : -1;
    uint32_t offset = t - (sign > 0 ? 1600 : 4400);
    if (offset > 1600)
        return 0;
    if (offset > 800)
        offset = 1600 - offset;
    return sign * (offset >= 300 ? 19 : (19 + wave(offset, 600, 19)) / 2);
}

static int blink(const dmi_behavior_t *b, uint32_t t, int height)
{
    unsigned period = b->blink ? b->blink : IX_MOTION_BLINK_MS;
    unsigned duration = b->duration ? b->duration : IX_MOTION_BLINK_DURATION_MS;
    unsigned phase = t % period;
    if (phase < IX_MOTION_BLINK_AT_MS || phase > IX_MOTION_BLINK_AT_MS + duration)
        return height;
    return 7 + (height - 7) * (128 - wave(phase - IX_MOTION_BLINK_AT_MS, duration, 128)) / 256;
}

void dmi_behavior_enter(dmi_behavior_t *b, dmi_face_state_t state, unsigned mood, uint32_t now)
{
    *b = (dmi_behavior_t){
        .state = (unsigned)state < DMI_FACE_COUNT ? state : DMI_FACE_ERROR,
        .mood = mood <= 3 ? mood : 0,
        .since = now,
        .last_audio = now,
    };
}

uint8_t dmi_face_pcm_level(const int16_t *samples, unsigned count, unsigned stride)
{
    if (!count || !stride)
        return 0;
    uint64_t sum = 0;
    for (unsigned i = 0; i < count; ++i) {
        int v = samples[i * stride];
        sum += v < 0 ? -v : v;
    }
    unsigned level = (unsigned)(sum / count) / 14;
    return level > 255 ? 255 : level;
}

unsigned dmi_face_audio_pose(const uint8_t *metadata, uint8_t level)
{
    unsigned id = 0, vowel = 0;
    if (metadata) {
        float p[7];
        memcpy(p, metadata + 1, sizeof p);
        id = metadata[0];
        vowel = p[1] < IX_VISEME_CLOSED ? 0 : p[3] > IX_VISEME_ROUNDED / 100.f ? (p[0] < IX_VISEME_NARROW ? 4 : 2)
              : p[4] > IX_VISEME_TEETH / 100.f ? 3 : p[1] < IX_VISEME_SHALLOW ? 5 : 1;
    }
    return id | (vowel << 8) | (level << 16);
}

void dmi_behavior_audio(dmi_behavior_t *b, uint8_t level, uint32_t now)
{
    if (b->state != DMI_FACE_SPEAKING)
        return;
    // Fast attack, short release. Stale frames cannot keep the mouth open.
    if (level >= b->level || now - b->last_audio > 120)
        b->level = level;
    else
        b->level = (2 * b->level + level) / 3;
    b->last_audio = now;
}

void dmi_behavior_look(dmi_behavior_t *b, int direction, uint32_t now)
{
    // Simulated head movement only. Entering any other state cancels it.
    if (b->state != DMI_FACE_CURIOUS)
        return;
    b->direction = (direction > 0) - (direction < 0);
    b->since = now;
}

dmi_pose_t dmi_behavior_pose(const dmi_behavior_t *b, uint32_t now)
{
    uint32_t t = now - b->since;
    dmi_face_state_t state = b->state;
    if (state == DMI_FACE_IDLE && t >= DMI_FACE_SLEEP_MS) {
        state = DMI_FACE_SLEEPING;
        t -= DMI_FACE_SLEEP_MS;
    }
    dmi_pose_t p = {.expression = state, .color = 0x64eaff, .eye_height = 84, .lift = wave(t, 3200, 3)};
    switch (state) {
    case DMI_FACE_IDLE:
        p.gaze_x = glance(t);
        p.gaze_y = p.gaze_x / 5;
        p.eye_height = blink(b, t, 84);
        break;
    case DMI_FACE_LISTENING:
        p.pulse = wave(t, 1500, 10);
        p.color = 0x5df2c7;
        p.eye_height = 96;
        p.lift = -3;
        break;
    case DMI_FACE_THINKING:
        p.pulse = (int)((t / 305) % 3);
        p.color = 0xb4a1ff;
        p.eye_height = 62;
        p.gaze_y = -12;
        p.gaze_x = wave(t, 2350, 23);
        break;
    case DMI_FACE_SPEAKING:
        p.jaw = now - b->last_audio < (b->hold ? b->hold : IX_MOTION_HOLD_MS) ? b->level * 45 / 255 : 0;
        p.eye_height = blink(b, t, 82);
        if (b->mood == 1)
            p.expression = DMI_FACE_HAPPY;
        if (b->mood == 2)
            p.expression = DMI_FACE_CURIOUS;
        if (b->mood == 3)
            p.color = 0xffbece;
        break;
    case DMI_FACE_CONFUSED:
        p.color = 0xffb472;
        p.tilt = wave(t, 2200, 8);
        p.eye_height = 54;
        break;
    case DMI_FACE_SLEEPING:
        p.color = 0x8b9fc7;
        p.lift = wave(t, 3900, 5);
        p.eye_height = 0;
        break;
    case DMI_FACE_OFFLINE:
        p.color = 0x98aec9;
        p.lift = 0;
        p.eye_height = 12;
        break;
    case DMI_FACE_ERROR:
        p.color = 0xff827f;
        p.lift = 0;
        break;
    default:
        break;
    }
    if (p.expression == DMI_FACE_HAPPY) {
        p.pulse = wave(t, 1500, 10);
        p.color = 0xffda75;
        p.lift = wave(t, 1250, 5);
    } else if (p.expression == DMI_FACE_CURIOUS) {
        p.color = 0x79dbff;
        p.tilt = 12 + wave(t, 2100, 4);
        p.gaze_x = 8;
        p.eye_height = blink(b, t, 83);
        if (b->direction) {
            uint32_t u = t < 350 ? t : t < 1150 ? 350 : t < 1500 ? 1500 - t : 0;
            p.gaze_x = b->direction * (32 + wave(u, 700, 32)) / 2;
            p.tilt = p.gaze_x / 3;
        }
    }
    return p;
}
