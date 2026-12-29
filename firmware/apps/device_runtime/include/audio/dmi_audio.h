#pragma once

// Initial PCM profile from SD-002. Verify with the codec on the target board.
enum {
    DMI_AUDIO_HZ = 16000,
    DMI_AUDIO_FRAME_MS = 20,
    DMI_AUDIO_CHANNELS = 1,
    DMI_AUDIO_BITS = 16,
    DMI_AUDIO_FRAME_BYTES =
        DMI_AUDIO_HZ * DMI_AUDIO_FRAME_MS / 1000 * DMI_AUDIO_CHANNELS * DMI_AUDIO_BITS / 8
};

#include <stdbool.h>
#include <stdatomic.h>
typedef enum { DMI_MIC_CLOSED, DMI_MIC_LOCAL, DMI_MIC_SESSION } dmi_mic_owner_t;
typedef struct { atomic_int current; } dmi_mic_lease_t;
bool dmi_mic_take(dmi_mic_lease_t *lease, dmi_mic_owner_t owner);
bool dmi_mic_drop(dmi_mic_lease_t *lease, dmi_mic_owner_t owner);
