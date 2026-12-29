#include "dmi_codec.h"
#include "dmi_audio.h"
#ifdef DMI_OPUS_ENABLED
#include <opus.h>
#include <string.h>

static OpusEncoder *encoder;
static OpusDecoder *decoder;

void dmi_codec_stop(void)
{
    if (encoder) opus_encoder_destroy(encoder);
    if (decoder) opus_decoder_destroy(decoder);
    encoder = NULL;
    decoder = NULL;
}

bool dmi_codec_start(void)
{
    dmi_codec_stop();
    int error;
    encoder = opus_encoder_create(DMI_AUDIO_HZ, 1, OPUS_APPLICATION_VOIP, &error);
    if (encoder && error == OPUS_OK &&
        opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(2)) == OPUS_OK &&
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(20000)) == OPUS_OK) {
        decoder = opus_decoder_create(DMI_AUDIO_HZ, 1, &error);
        if (decoder && error == OPUS_OK) return true;
    }
    dmi_codec_stop();
    return false;
}

int dmi_encode(const uint8_t *pcm, uint8_t *packet)
{
    opus_int16 samples[DMI_AUDIO_FRAME_BYTES / 2];
    if (!encoder || !pcm || !packet) return -1;
    memcpy(samples, pcm, sizeof samples);
    return opus_encode(encoder, samples, DMI_AUDIO_FRAME_BYTES / 2, packet, DMI_PACKET_MAX);
}

bool dmi_decode(const uint8_t *packet, size_t length, uint8_t *pcm)
{
    opus_int16 samples[DMI_AUDIO_FRAME_BYTES / 2];
    if (!decoder || !packet || !pcm || !length || length > DMI_PACKET_MAX ||
        opus_packet_get_nb_samples(packet, length, DMI_AUDIO_HZ) != DMI_AUDIO_FRAME_BYTES/2 ||
        opus_decode(decoder, packet, length, samples, DMI_AUDIO_FRAME_BYTES/2, 0) != DMI_AUDIO_FRAME_BYTES/2)
        return false;
    memcpy(pcm, samples, sizeof samples);
    return true;
}
#else
bool dmi_codec_start(void) { return false; }
void dmi_codec_stop(void) {}
int dmi_encode(const uint8_t *pcm, uint8_t *packet) { (void)pcm; (void)packet; return -1; }
bool dmi_decode(const uint8_t *packet, size_t length, uint8_t *pcm)
{
    (void)packet; (void)length; (void)pcm;
    return false;
}
#endif
