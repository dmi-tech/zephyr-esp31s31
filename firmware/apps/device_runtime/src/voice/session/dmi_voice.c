#include "dmi_voice.h"

#include <string.h>

static bool same_id(const char *a, const char *b)
{
    return a && b && *a && strcmp(a, b) == 0;
}

bool dmi_voice_matches(const dmi_frame_key_t *expected, const dmi_frame_key_t *incoming)
{
    return expected && incoming &&
           expected->epoch == incoming->epoch && expected->seq == incoming->seq &&
           same_id(expected->session_id, incoming->session_id) &&
           same_id(expected->turn_id, incoming->turn_id);
}
