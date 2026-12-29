#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "voice_session.h"
#include "dmi_codec.h"
#include "robot_profile.h"
#include "progress.h"

int main(int argc, char **argv)
{
    uint8_t frame[DMI_VOICE_MAX] = {0};
    int16_t pcm[DMI_VOICE_SAMPLES];
    for (int i = 0; i < DMI_VOICE_SAMPLES; ++i) pcm[i] = (i % 24 - 12) * 300;
    assert(dmi_codec_start());
    dmi_voice_session_t s = {.epoch = 1, .face = DMI_FACE_IDLE};
    assert(dmi_voice_start_captions(&s, frame, 0, 0, 1, 2) == 37);
    for (unsigned tick = 0; tick < 32; ++tick) {
        int n = dmi_voice_pack_opus(frame, dmi_voice_capture(&s, frame, pcm));
        assert(n > DMI_VOICE_HEADER && n <= DMI_VOICE_HEADER + DMI_PACKET_MAX);
        int count = n - DMI_VOICE_HEADER;
        memmove(frame+34, frame+32, count);
        frame[3] = DMI_VOICE_PCM;
        frame[32] = count >> 8;
        frame[33] = (uint8_t) count;
        memset(frame+n+2, 0, 29);
        frame[n+2] = 48;
        assert(dmi_voice_unpack_opus(frame, n+31, DMI_VOICE_MAX) == 701 && frame[672] == 48);
    }
    assert(dmi_voice_unpack_opus(frame, 34, DMI_VOICE_MAX) == -1);
    dmi_codec_stop();
    assert(!dmi_decode(frame, 30, frame));
    struct avatar a = {.voice = 3};
    assert(avatar_read(&a, "164512", 6) && a.tint == 5 && a.idle == 64 && a.voice == 2);
    assert(!avatar_read(&a, "165510", 6) && a.voice == 2);
    assert(avatar_read(&a, "001004", 6) && a.voice == 2);
    assert(argc == 2);
    FILE *fp = fopen(argv[1], "rb");
    struct robot_profile p;
    assert(fp && fread(&p, 1, sizeof p, fp) == sizeof p && fgetc(fp) == EOF);
    fclose(fp);
    assert(profile_valid(&p, true));
    assert(!profile_valid(&p, false));
    uint32_t crc = progress_crc32(&p, sizeof p - 4);
    for (int i = 0; i < 4; ++i) assert(p.crc[i] == (uint8_t)(crc >> (24-8*i)));
    p.host[0] = '\r';
    assert(!profile_valid(&p, true));
    p.host[0] = 'a';
    p.password[0] = 0;
    assert(!profile_valid(&p, true));
    p.ssid[0] = 0;
    assert(profile_valid(&p, false));
    p.volume = 255;
    assert(!profile_valid(&p, false));
    puts("PASS: Opus 32 packets, R1 metadata, avatar and private provisioning ABI");
}
