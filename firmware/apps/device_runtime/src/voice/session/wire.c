#include "voice_session.h"
#include "dmi_codec.h"
#include <string.h>

int dmi_voice_pack_opus(uint8_t *frame, int n)
{
    if (!frame || n < DMI_VOICE_HEADER || n > DMI_VOICE_MAX) return -1;
    if (frame[3] != DMI_VOICE_AUDIO) return n;
    if (n != DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES) return -1;
    int size = dmi_encode(frame + DMI_VOICE_HEADER, frame + DMI_VOICE_HEADER);
    return size > 0 ? DMI_VOICE_HEADER + size : -1;
}

int dmi_voice_unpack_opus(uint8_t *frame, int n, size_t capacity)
{
    if (!frame || n < DMI_VOICE_HEADER || n > DMI_VOICE_MAX || (size_t)n > capacity) return -1;
    if (frame[3] != DMI_VOICE_PCM) return n;
    if (n < DMI_VOICE_HEADER + 3) return -1;
    uint8_t *body = frame + DMI_VOICE_HEADER;
    int length = body[0] * 256 + body[1];
    int pose = n - DMI_VOICE_HEADER - 2 - length;
    int total = DMI_VOICE_HEADER + DMI_AUDIO_FRAME_BYTES + pose;
    if ((pose != 0 && pose != 29) || (size_t)total > capacity || length > DMI_PACKET_MAX)
        return -1;
    if (pose) memmove(body + DMI_AUDIO_FRAME_BYTES, body + 2 + length, pose);
    return dmi_decode(body + 2, length, body) ? total : -1;
}
