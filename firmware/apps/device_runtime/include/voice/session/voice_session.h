#pragma once
#include "dmi_voice.h"
#include "dmi_audio.h"
#include "dmi_face.h"
#include "interaction.g.h"
#include <stddef.h>

// SD-002. Network integers are big endian. Audio samples are little endian.
enum { DMI_VOICE_HEADER = IX_HEADER_BYTES, DMI_VOICE_MAX = IX_MAX_PACKET, DMI_VOICE_SAMPLES = IX_SAMPLES, DMI_VOICE_LIMIT = 600 };
enum dmi_voice_kind {
    DMI_VOICE_START = 1,
    DMI_VOICE_AUDIO,
    DMI_VOICE_END,
    DMI_VOICE_CANCEL,
    DMI_VOICE_PROGRESS = 6,
    DMI_VOICE_DRAINED,
    DMI_VOICE_HELLO = 16,
    DMI_VOICE_TRANSCRIPT,
    DMI_VOICE_REPLY,
    DMI_VOICE_PCM,
    DMI_VOICE_DONE,
    DMI_VOICE_ERROR,
    DMI_VOICE_CANCELLED,
    DMI_VOICE_CAPTION,
    DMI_VOICE_APPEND,
    DMI_VOICE_DRAIN
};
enum dmi_voice_result { DMI_VOICE_IGNORE, DMI_VOICE_OK, DMI_VOICE_PLAY, DMI_VOICE_NO_SPEECH, DMI_VOICE_GAP = -1 };
typedef struct {
    unsigned char id[16];
    uint32_t epoch, turn, tx, rx;
    unsigned frames, quiet, voiced;
    dmi_face_state_t face;
    unsigned mood;
    bool replied, heard, routed, extended, more, lcd;
    uint8_t mode, language;
    bool captions, requested_ix;
    /* Agreed once per authenticated connection, counters reset per turn. */
    uint8_t playback_window;
    bool awaiting_cue, draining, drained;
    uint32_t delivered, acknowledged;
    uint8_t interaction[IX_HELLO_BYTES];
    uint16_t remaining;
    int rx_error; /* Local errno for the first rejected receive transition. */
} dmi_voice_session_t;
enum { DMI_VOICE_PREROLL = 12 };
typedef struct {
    unsigned count, loud;
    unsigned output[DMI_VOICE_PREROLL];
    int16_t input[DMI_VOICE_PREROLL][DMI_VOICE_SAMPLES];
} dmi_voice_interrupt_t;
// Only a sustained onset may move a locally buffered phrase onto the wire.
bool dmi_voice_onset(dmi_voice_interrupt_t *gate, const int16_t *samples);
int dmi_voice_start_captions(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language, uint8_t voice, uint8_t speed);
int dmi_voice_progress(dmi_voice_session_t *s, uint8_t *out, uint32_t consumed, bool quiet);
int dmi_voice_start_lcd(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language, uint8_t voice, uint8_t speed);
int dmi_voice_start_extended(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language);
bool dmi_voice_cancel_ack(const dmi_voice_session_t *s, const uint8_t *in, size_t n);
bool dmi_voice_interrupted(dmi_voice_interrupt_t *gate, const int16_t *mic, const int16_t *output);
void dmi_voice_init(dmi_voice_session_t *s, const unsigned char id[16]);
int dmi_voice_start(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language);
int dmi_voice_start_routed(dmi_voice_session_t *s, uint8_t *out, uint8_t mode, uint8_t language);
int dmi_voice_capture(dmi_voice_session_t *s, uint8_t *out, const int16_t *samples);
bool dmi_voice_endpoint(const dmi_voice_session_t *s);
int dmi_voice_end(dmi_voice_session_t *s, uint8_t *out);
int dmi_voice_cancel(dmi_voice_session_t *s, uint8_t *out);
void dmi_voice_offline(dmi_voice_session_t *s);
int dmi_voice_receive(dmi_voice_session_t *s, const uint8_t *in, size_t n);

// Transform audio only when both sides selected may.opus.v1.
int dmi_voice_pack_opus(uint8_t *frame, int n);
int dmi_voice_unpack_opus(uint8_t *frame, int n, size_t capacity);
