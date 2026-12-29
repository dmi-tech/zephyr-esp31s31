#pragma once

#include <stdbool.h>
#include <stdint.h>

// Identifiers must remain valid until the consumer discards the frame.
typedef struct {
    const char *session_id;
    uint64_t epoch;
    const char *turn_id;
    uint64_t seq;
} dmi_frame_key_t;

bool dmi_voice_matches(const dmi_frame_key_t *expected, const dmi_frame_key_t *incoming);
