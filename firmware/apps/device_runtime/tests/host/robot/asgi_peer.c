/* Test-only, in-process bridge. Link the same state machine and packet codec
 * as the target. Python supplies transport only, using ASGI or loopback WSS. */
#include <string.h>
#include "voice_session.h"
#include "dmi_codec.h"

static dmi_voice_session_t peer;
static uint8_t frame[DMI_VOICE_MAX];

static uint8_t last_pose, last_level;
static int output_bytes;

/* PC-only playback probe. Expose only the current decoded reply, never the
 * header, microphone, credentials or the user's transcript. */
int host_output(void *out, int capacity)
{
    if (!out || !output_bytes || capacity < output_bytes) return 0;
    memcpy(out, frame + DMI_VOICE_HEADER, output_bytes);
    return output_bytes;
}

void host_negotiate(void) { peer.requested_ix = true; }
void host_window(uint8_t window) { peer.playback_window = window; }
int host_progress(uint8_t *out, uint32_t consumed, int quiet)
{
    return dmi_voice_progress(&peer, out, consumed, quiet != 0);
}
int host_pose(void) { return last_pose; }
int host_level(void) { return last_level; }

int host_open(const uint8_t *sid)
{
    output_bytes = 0;
    dmi_voice_init(&peer, sid);
    return dmi_codec_start();
}

int host_read(const uint8_t *input, int length)
{
    output_bytes = 0;
    if (length < DMI_VOICE_HEADER || length > DMI_VOICE_MAX) return -1;
    memcpy(frame, input, length);
    int n = dmi_voice_unpack_opus(frame, length, sizeof(frame));
    if (n < DMI_VOICE_HEADER) return -1;
    if (frame[3] == DMI_VOICE_CANCELLED)
        return dmi_voice_cancel_ack(&peer, frame, n) ? DMI_VOICE_CANCELLED : -1;
    int result = dmi_voice_receive(&peer, frame, n);
    if (result != DMI_VOICE_OK && result != DMI_VOICE_PLAY) return -1;
    if (result == DMI_VOICE_PLAY) {
        output_bytes = n - DMI_VOICE_HEADER;
        int16_t samples[DMI_VOICE_SAMPLES];
        size_t end = DMI_VOICE_HEADER + sizeof samples;
        memcpy(samples, frame + DMI_VOICE_HEADER, sizeof samples);
        last_level = dmi_face_pcm_level(samples, DMI_VOICE_SAMPLES, 1);
        last_pose = (size_t)n == end + 29 ? frame[end] : 0;
    }
    if (frame[3] == DMI_VOICE_DONE && !peer.more) return -1;
    return frame[3];
}

int host_send(uint8_t *out, int kind)
{
    output_bytes = 0;
    int16_t pcm[DMI_VOICE_SAMPLES];
    int size;
    switch (kind) {
    case DMI_VOICE_START:
        size = dmi_voice_start_captions(&peer, frame, 0, 0, 1, 2);
        break;
    case DMI_VOICE_AUDIO:
        for (int i = 0; i < DMI_VOICE_SAMPLES; i++) pcm[i] = (i % 24 - 12) * 300;
        size = dmi_voice_capture(&peer, frame, pcm);
        break;
    case DMI_VOICE_END:
        size = dmi_voice_end(&peer, frame);
        break;
    case DMI_VOICE_CANCEL:
        size = dmi_voice_cancel(&peer, frame);
        break;
    default:
        return -1;
    }
    size = dmi_voice_pack_opus(frame, size);
    if (size > 0) memcpy(out, frame, size);
    return size;
}

/* Feed a single mono 16 kHz sample block using the target's actual endpointer. */
int host_capture(uint8_t *out, const void *data, int length)
{
    output_bytes = 0;
    int16_t pcm[DMI_VOICE_SAMPLES];
    if (!data || length != sizeof pcm) return -1;
    memcpy(pcm, data, sizeof pcm);
    int n = dmi_voice_pack_opus(frame, dmi_voice_capture(&peer, frame, pcm));
    if (n > 0) memcpy(out, frame, n);
    return n;
}

int host_endpoint(void) { return dmi_voice_endpoint(&peer); }
