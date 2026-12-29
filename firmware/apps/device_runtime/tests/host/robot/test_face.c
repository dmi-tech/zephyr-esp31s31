#include "dmi_face.h"
#include <assert.h>
#include <limits.h>

int main(void)
{
    dmi_behavior_t b;
    for (int state = 0; state < DMI_FACE_COUNT; ++state) {
        dmi_behavior_enter(&b, state, 0, 0);
        assert(dmi_behavior_pose(&b, 0).expression == (dmi_face_state_t)state);
    }
    dmi_behavior_enter(&b, DMI_FACE_IDLE, 0, 0);
    assert(dmi_behavior_pose(&b, 1090).eye_height < 10);
    assert(dmi_behavior_pose(&b, 2450).gaze_x > 0);
    assert(dmi_behavior_pose(&b, 5150).gaze_x < 0);
    assert(dmi_behavior_pose(&b, 59999).expression == DMI_FACE_IDLE);
    assert(dmi_behavior_pose(&b, 60000).expression == DMI_FACE_SLEEPING);
    dmi_behavior_enter(&b, DMI_FACE_IDLE, 0, UINT32_MAX - 99);
    assert(dmi_behavior_pose(&b, 59900).expression == DMI_FACE_SLEEPING);
    dmi_behavior_enter(&b, DMI_FACE_LISTENING, 0, 40);
    assert(!dmi_behavior_pose(&b, 2040).gaze_x && dmi_behavior_pose(&b, 2040).eye_height > 84);
    dmi_behavior_enter(&b, DMI_FACE_THINKING, 0, 0);
    assert(dmi_behavior_pose(&b, 0).gaze_x < 0 && dmi_behavior_pose(&b, 1150).gaze_x > 0);
    const int16_t samples[] = {0, INT16_MIN, 0, INT16_MAX};
    assert(!dmi_face_pcm_level(samples, 2, 2));
    assert(dmi_face_pcm_level(samples + 1, 2, 2) == 255);
    dmi_behavior_enter(&b, DMI_FACE_SPEAKING, 1, 0);
    assert(dmi_behavior_pose(&b, 0).expression == DMI_FACE_HAPPY);
    dmi_behavior_audio(&b, 255, 20);
    assert(dmi_behavior_pose(&b, 40).jaw > 40);
    assert(!dmi_behavior_pose(&b, 200).jaw);
    dmi_behavior_enter(&b, DMI_FACE_SPEAKING, 2, 200);
    assert(dmi_behavior_pose(&b, 200).expression == DMI_FACE_CURIOUS);
    dmi_behavior_enter(&b, DMI_FACE_OFFLINE, 0, 220);
    dmi_behavior_audio(&b, 255, 240);
    assert(!dmi_behavior_pose(&b, 245).jaw);
    assert(dmi_behavior_pose(&b, 60000 + 220).expression == DMI_FACE_OFFLINE);
    for (int d = -1; d <= 1; d += 2) {
        dmi_behavior_enter(&b, DMI_FACE_CURIOUS, 0, 0);
        dmi_behavior_look(&b, d, 10);
        assert(dmi_behavior_pose(&b, 10).gaze_x == 0);
        assert(dmi_behavior_pose(&b, 500).gaze_x == 32 * d);
        assert(dmi_behavior_pose(&b, 1510).gaze_x == 0);
        dmi_behavior_enter(&b, DMI_FACE_ERROR, 0, 200);
        assert(!b.direction);
    }
    return 0;
}
