#include <assert.h>
#include <stddef.h>
#include "dmi_audio.h"
#include "dmi_face.h"
#include "dmi_voice.h"

int main(void)
{
    _Static_assert(DMI_AUDIO_FRAME_BYTES == 640, "Unexpected PCM frame size");
    dmi_frame_key_t expected = {"session-a", 2, "lesson", 4};
    dmi_frame_key_t incoming = expected;
    assert(dmi_voice_matches(&expected, &incoming));
    assert(!dmi_voice_matches(NULL, &incoming)); // Cancelled locally
    incoming.epoch = 1;
    assert(!dmi_voice_matches(&expected, &incoming));
    incoming = expected;
    incoming.seq = 3;
    assert(!dmi_voice_matches(&expected, &incoming));
    incoming = expected;
    incoming.session_id = "session-b";
    assert(!dmi_voice_matches(&expected, &incoming));
    incoming = expected;
    incoming.turn_id = "other";
    assert(!dmi_voice_matches(&expected, &incoming));
    return 0;
}
