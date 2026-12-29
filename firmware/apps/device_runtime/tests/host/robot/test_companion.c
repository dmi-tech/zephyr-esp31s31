#include "voice_session.h"
#include <assert.h>
#include <string.h>

static const uint8_t id[16] = {7, 1, 3};
static uint8_t frame[DMI_VOICE_MAX];
static int16_t samples[DMI_VOICE_SAMPLES];
static dmi_voice_session_t state;

// Test packets are encoded independently of the firmware writer.
static int incoming(uint8_t kind, uint8_t turn, uint8_t seq, size_t payload)
{
    memset(frame, 0, sizeof frame);
    memcpy(frame, "R1\1", 3);
    frame[3] = kind;
    memcpy(frame + 4, id, 16);
    frame[23] = 77;
    frame[27] = turn;
    frame[31] = seq;
    return dmi_voice_receive(&state, frame, DMI_VOICE_HEADER + payload);
}

/* Same published wire vector as the Dart decoder and Portal encoder. */
static void negotiation(void)
{
    const uint8_t greeting[] = {2,64,1,64,5,1,2,2,3,80,14,18,1,3,94,24,0,0,0,0,42};
    _Static_assert(sizeof greeting == IX_HELLO_BYTES, "versioned HELLO");
    const unsigned length = DMI_VOICE_HEADER + sizeof greeting;
    dmi_voice_init(&state, id);
    memset(frame, 0, sizeof frame);
    memcpy(frame, "R1\1", 3);
    frame[3] = DMI_VOICE_HELLO;
    memcpy(frame + 4, id, 16);
    frame[23] = 77;
    memcpy(frame + DMI_VOICE_HEADER, greeting, sizeof greeting);
    assert(dmi_voice_receive(&state, frame, length) == DMI_VOICE_GAP);
    for (unsigned i = 0; i < IX_OFFSET_REVISION; ++i) {
        dmi_voice_init(&state, id);
        state.requested_ix = true;
        frame[DMI_VOICE_HEADER + i] = 255;
        assert(dmi_voice_receive(&state, frame, length) == DMI_VOICE_GAP);
        frame[DMI_VOICE_HEADER + i] = greeting[i];
    }
    dmi_voice_init(&state, id);
    state.requested_ix = true;
    assert(dmi_voice_receive(&state, frame, length - 1) == DMI_VOICE_GAP);
    dmi_voice_init(&state, id);
    state.requested_ix = true;
    frame[DMI_VOICE_HEADER + IX_OFFSET_SUBTITLES] = IX_SPEAKER_USER;
    assert(dmi_voice_receive(&state, frame, length) == DMI_VOICE_GAP);
    frame[DMI_VOICE_HEADER + IX_OFFSET_SUBTITLES] = IX_SPEAKER_AI;
    dmi_voice_init(&state, id);
    state.requested_ix = true;
    assert(dmi_voice_receive(&state, frame, length) == DMI_VOICE_OK);
    assert(dmi_voice_start_captions(&state, frame, 0, 0, 1, 2) == DMI_VOICE_HEADER + 9);
    assert(memcmp(frame + DMI_VOICE_HEADER + 5, greeting + IX_OFFSET_REVISION, 4) == 0);
    dmi_voice_offline(&state);
    assert(!state.requested_ix && !state.interaction[IX_OFFSET_VERSION]);
    dmi_voice_init(&state, id);
    state.requested_ix = true;
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
    assert(dmi_voice_start_captions(&state, frame, 0, 0, 1, 2) == DMI_VOICE_HEADER + 5);
}

int main(void)
{
    negotiation();
    dmi_voice_init(&state, id);
    assert(!dmi_voice_start(&state, frame, 0, 0));
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
    assert(!dmi_voice_start(&state, frame, 3, 0));
    assert(dmi_voice_start(&state, frame, 1, 1) == 34);
    /* Wire contract from the first provisioned devices, independent of enum names. */
    static const uint8_t expected_start[34] = {
        'R', '1', 1, 1, 7, 1, 3, [23] = 77, [27] = 1, [32] = 1, 1
    };
    assert(!memcmp(frame, expected_start, sizeof expected_start));
    assert(!dmi_voice_start(&state, frame, 0, 0));
    assert(!dmi_voice_end(&state, frame));
    for (unsigned j = 0; j < DMI_VOICE_SAMPLES; j++)
        samples[j] = INT16_MIN;
    for (int i = 0; i < 5; i++)
        assert(dmi_voice_capture(&state, frame, samples) == 672);
    assert(frame[31] == 5 && frame[32] == 0 && frame[33] == 128);
    memset(samples, 0, sizeof samples);
    for (int i = 0; i < 38; i++) {
        assert(!dmi_voice_endpoint(&state));
        assert(dmi_voice_capture(&state, frame, samples) == 672);
    }
    assert(dmi_voice_endpoint(&state));
    assert(dmi_voice_end(&state, frame) == 32 && frame[3] == 3 && frame[31] == 44);
    assert(incoming(DMI_VOICE_TRANSCRIPT, 1, 0, 4) == DMI_VOICE_OK);
    assert(incoming(DMI_VOICE_REPLY, 1, 1, 7) == DMI_VOICE_OK);
    assert(incoming(DMI_VOICE_PCM, 1, 2, 640) == DMI_VOICE_PLAY);
    assert(incoming(DMI_VOICE_PCM, 1, 2, 640) == DMI_VOICE_IGNORE);
    frame[23] = 76;
    frame[31] = 3;
    assert(dmi_voice_receive(&state, frame, 672) == DMI_VOICE_IGNORE);
    frame[23] = 77;
    frame[4] = 9;
    assert(dmi_voice_receive(&state, frame, 672) == DMI_VOICE_IGNORE);
    assert(dmi_voice_cancel(&state, frame) == 32 && frame[3] == 4);
    assert(incoming(DMI_VOICE_PCM, 1, 3, 640) == DMI_VOICE_IGNORE);
    assert(dmi_voice_start(&state, frame, 2, 1) == 34);
    assert(incoming(DMI_VOICE_DONE, 1, 4, 0) == DMI_VOICE_IGNORE);
    for (int i = 0; i < 250; i++) {
        assert(!dmi_voice_endpoint(&state));
        assert(dmi_voice_capture(&state, frame, samples) == 672);
    }
    assert(dmi_voice_endpoint(&state));
    assert(dmi_voice_end(&state, frame));
    assert(incoming(DMI_VOICE_ERROR, 2, 0, 9) == DMI_VOICE_OK && state.face == DMI_FACE_ERROR);
    assert(dmi_voice_cancel(&state, frame));
    assert(dmi_voice_start(&state, frame, 0, 0));
    for (unsigned i = 0; i < DMI_VOICE_SAMPLES; i++)
        samples[i] = 1200;
    for (int i = 0; i < 600; i++) {
        assert(!dmi_voice_endpoint(&state));
        assert(dmi_voice_capture(&state, frame, samples) == 672);
    }
    assert(dmi_voice_endpoint(&state) && !dmi_voice_capture(&state, frame, samples));
    assert(dmi_voice_end(&state, frame));
    assert(incoming(DMI_VOICE_PCM, 3, 1, 640) == DMI_VOICE_GAP);
    assert(incoming(DMI_VOICE_PCM, 3, 0, 640) == DMI_VOICE_IGNORE);
    dmi_voice_offline(&state);
    assert(!state.epoch && !dmi_voice_start(&state, frame, 1, 1));
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_IGNORE);
    dmi_voice_init(&state, id);
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
    assert(dmi_voice_start_routed(&state, frame, 0, 0) == 35 && frame[34] == 1);
    assert(dmi_voice_capture(&state, frame, samples) == 672);
    assert(dmi_voice_end(&state, frame));
    assert(incoming(DMI_VOICE_TRANSCRIPT, 1, 0, 2) == DMI_VOICE_OK);
    assert(incoming(DMI_VOICE_REPLY, 1, 1, 2) == DMI_VOICE_OK);
    assert(incoming(DMI_VOICE_PCM, 1, 2, 640) == DMI_VOICE_PLAY);
    frame[3] = DMI_VOICE_DONE;
    frame[31] = 3;
    frame[32] = frame[33] = 1;
    assert(dmi_voice_receive(&state, frame, 34) == DMI_VOICE_OK && state.mode == 1 && state.language == 1);
    assert(dmi_voice_start_routed(&state, frame, state.mode, state.language) == 35);
    assert(frame[32] == 1 && frame[33] == 1);
    assert(dmi_voice_cancel(&state, frame));
    assert(incoming(DMI_VOICE_PCM, 1, 4, 640) == DMI_VOICE_IGNORE);
    dmi_voice_interrupt_t gate = {0};
    int16_t near[2 * DMI_VOICE_SAMPLES] = {0}, far[2 * DMI_VOICE_SAMPLES] = {0};
    for (int i = 0; i < 2 * DMI_VOICE_SAMPLES; i++)
        near[i] = far[i] = (i % 4 < 2 ? -1600 : 1600);
    for (int i = 0; i < 20; i++)
        assert(!dmi_voice_interrupted(&gate, near, far));
    for (int i = 0; i < 2 * DMI_VOICE_SAMPLES; i++)
        near[i] *= 3;
    for (int i = 0; i < 5; i++)
        assert(!dmi_voice_interrupted(&gate, near, far));
    assert(dmi_voice_interrupted(&gate, near, far));
    assert(gate.input[(gate.count - 1) % DMI_VOICE_PREROLL][0] == -4800);
    // Silence, including the eight-second visual reminder, never opens a turn.
    memset(&gate, 0, sizeof gate);
    memset(samples, 0, sizeof samples);
    for (int i=0; i<550; ++i)
        assert(!dmi_voice_onset(&gate, samples));
    for (int i=0; i<DMI_VOICE_SAMPLES; ++i)
        samples[i] = 1100;
    for (int i=0; i<4; ++i)
        assert(!dmi_voice_onset(&gate, samples));
    assert(dmi_voice_onset(&gate, samples));
    assert(gate.input[(gate.count - 5) % DMI_VOICE_PREROLL][0] == 1100);
    dmi_voice_init(&state, id);
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
    for (int i=1; i<=11; ++i) {
        assert(dmi_voice_start_extended(&state, frame, 0, 0) == 35 && frame[34] == 3);
        assert(dmi_voice_capture(&state, frame, samples) == 672);
        assert(dmi_voice_end(&state, frame));
        assert(incoming(DMI_VOICE_TRANSCRIPT, i, 0, 1) == DMI_VOICE_OK);
        assert(incoming(DMI_VOICE_REPLY, i, 1, 2) == DMI_VOICE_OK);
        assert(incoming(DMI_VOICE_PCM, i, 2, 640) == DMI_VOICE_PLAY);
        frame[3] = DMI_VOICE_DONE;
        frame[31] = 3;
        frame[34] = i < 11;
        assert(dmi_voice_receive(&state, frame, 35) == DMI_VOICE_OK && state.more == (i < 11));
        assert(dmi_voice_receive(&state, frame, 35) == DMI_VOICE_IGNORE);
        assert(incoming(DMI_VOICE_ERROR, i-1, 4, 1) == DMI_VOICE_IGNORE);
        assert(incoming(DMI_VOICE_ERROR, i, 3, 1) == DMI_VOICE_IGNORE);
        frame[23] = 76;
        frame[31] = 4;
        assert(dmi_voice_receive(&state, frame, 33) == DMI_VOICE_IGNORE);
        assert(state.face == DMI_FACE_IDLE);
    }
    assert(dmi_voice_start_extended(&state, frame, 0, 0));
    assert(dmi_voice_cancel(&state, frame));
    frame[3] = DMI_VOICE_CANCELLED;
    assert(dmi_voice_cancel_ack(&state, frame, DMI_VOICE_HEADER));
    frame[27]--;
    assert(!dmi_voice_cancel_ack(&state, frame, DMI_VOICE_HEADER));
    dmi_voice_init(&state, id);
    assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
    assert(!dmi_voice_start_lcd(&state, frame, 0, 0, 4, 0));
    assert(!dmi_voice_start_lcd(&state, frame, 0, 0, 2, 5));
    assert(dmi_voice_start_lcd(&state, frame, 0, 0, 2, 3) == 37);
    assert(frame[34] == 7 && frame[35] == 2 && frame[36] == 3);
    assert(dmi_voice_capture(&state, frame, samples));
    assert(dmi_voice_end(&state, frame));
    assert(incoming(DMI_VOICE_TRANSCRIPT, 1, 0, 1) == DMI_VOICE_OK);
    assert(incoming(DMI_VOICE_REPLY, 1, 1, 2) == DMI_VOICE_OK);
    frame[3] = DMI_VOICE_PCM;
    frame[31] = 2;
    frame[672] = 48;
    assert(dmi_voice_receive(&state, frame, 701) == DMI_VOICE_PLAY);
    frame[31]++;
    frame[672] = 49;
    assert(dmi_voice_receive(&state, frame, 701) == DMI_VOICE_GAP);
    for (unsigned test = 0; test < 6; ++test) {
        dmi_voice_init(&state, id);
        assert(incoming(DMI_VOICE_HELLO, 0, 0, 0) == DMI_VOICE_OK);
        assert(dmi_voice_start_captions(&state, frame, 0, 0, 2, 3) == 37 && frame[34] == 15);
        assert(dmi_voice_capture(&state, frame, samples));
        assert(dmi_voice_end(&state, frame));
        frame[3] = DMI_VOICE_TRANSCRIPT;
        frame[31] = 0;
        frame[32] = 0;
        frame[33] = 'Q';
        assert(dmi_voice_receive(&state, frame, 34) == DMI_VOICE_OK);
        assert(incoming(DMI_VOICE_REPLY, 1, 1, 2) == DMI_VOICE_OK);
        if (test == 1) {
            assert(incoming(DMI_VOICE_PCM, 1, 2, 640) == DMI_VOICE_GAP);
            continue;
        }
        frame[3] = DMI_VOICE_CAPTION;
        frame[31] = 2;
        frame[34] = test == 2 ? 0 : 2;
        memcpy(frame + 35, "Mây", 4);
        if (test == 5) frame[32] = 1; // Activity differs from the transcript.
        if (test == 2 || test >= 4) {
            // Test 4 truncates the two-byte â.
            assert(dmi_voice_receive(&state, frame, test == 4 ? 37 : 39) == DMI_VOICE_GAP);
            continue;
        }
        assert(dmi_voice_receive(&state, frame, 39) == DMI_VOICE_OK && state.remaining == 2);
        assert(incoming(DMI_VOICE_PCM, 1, 3, 640) == DMI_VOICE_PLAY && state.remaining == 1);
        if (test == 3) {
            assert(incoming(DMI_VOICE_DONE, 1, 4, 3) == DMI_VOICE_GAP);
            continue;
        }
        assert(incoming(DMI_VOICE_PCM, 1, 4, 640) == DMI_VOICE_PLAY && !state.remaining);
        assert(incoming(DMI_VOICE_DONE, 1, 5, 3) == DMI_VOICE_OK);
    }
    return 0;
}
