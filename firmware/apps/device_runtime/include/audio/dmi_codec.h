#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// One codec pair per voice WSS session. Packets carry exactly 20 ms of mono audio.
enum { DMI_PACKET_MAX = 512 };
bool dmi_codec_start(void);
void dmi_codec_stop(void);
int dmi_encode(const uint8_t *pcm, uint8_t *packet);
bool dmi_decode(const uint8_t *packet, size_t length, uint8_t *pcm);
