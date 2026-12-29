#pragma once
#include "dmi_audio.h"
#include "esp_codec_dev.h"

bool dmi_mic_open(esp_codec_dev_handle_t mic, esp_codec_dev_sample_info_t *fmt, dmi_mic_owner_t owner);
void dmi_mic_close(esp_codec_dev_handle_t mic, dmi_mic_owner_t owner);
