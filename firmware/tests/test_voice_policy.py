"""Check the compiled endpoint policy independently of hardware and private clips."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "apps/device_runtime"


class VoicePolicy(unittest.TestCase):
    def test_warm_turn_counts_the_whole_preroll_but_not_failed_writes(self):
        # Use the actual application write path with just the socket and UI stubbed.
        source = (APP / "src/application/companion_main.c").read_text()
        path = source[source.index("static bool send_input("):source.index("static bool interrupt_turn(")]
        body = r"""
#include <assert.h>
#include <string.h>
#include "voice_session.h"
#define MIN(a,b) ((a)<(b)?(a):(b))
#define CONFIG_DMIS31_AUDIO_CHECK 1
#define k_msgq_num_used_get(q) 0
static struct {
    dmi_voice_session_t session;
    dmi_voice_interrupt_t gate;
    uint8_t tx[DMI_VOICE_MAX];
    struct { uint8_t voice; } avatar;
    struct { uint8_t speed; } profile;
} d;
static unsigned written, observed, reject_at;
static bool running(void) { return true; }
static void ui_clear(void) {}
static void ui_state(int face, int level) {}
static bool link_send(const uint8_t *packet, int n) {
    assert(n > 0);
    if (packet[3] != DMI_VOICE_AUDIO) return true;
    if (written == reject_at) return false;
    ++written;
    return true;
}
static void check_audio_input(unsigned q, unsigned voiced, unsigned quiet,
                              const int16_t *pcm, size_t n) {
    assert(observed + 1 == written && n == DMI_VOICE_SAMPLES);
    assert(pcm[0] == 3 + (int)observed);
    ++observed;
}
""" + path + r"""
int main(void) {
    int16_t frame[DMI_VOICE_SAMPLES] = {0};
    d.session.epoch = 1;
    d.session.face = DMI_FACE_IDLE;
    d.profile.speed = d.avatar.voice = 1;
    for (unsigned i=0; i<DMI_VOICE_PREROLL+3; i++) {
        frame[0] = i;
        dmi_voice_onset(&d.gate, frame);
    }
    reject_at = DMI_VOICE_PREROLL + 1;
    assert(start_turn() && observed == DMI_VOICE_PREROLL && d.gate.count == 0);
    frame[0]++;
    assert(send_input(&d.session, frame));
    assert(!send_input(&d.session, frame));
    assert(written == reject_at && observed == written);
}
"""
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / "preroll"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-Iinclude/audio",
                            "-Iinclude/voice/session", "-Iinclude/face/lcd",
                            "src/voice/session/voice_session.c", "-x", "c", "-", "-o", exe],
                           cwd=APP, input=body, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_bounded_playout_rejects_unordered_or_premature_events(self):
        body = r"""
#include <assert.h>
#include <string.h>
#include "voice_session.h"
static int receive(dmi_voice_session_t *s, int kind, int count)
{
    uint8_t in[DMI_VOICE_MAX] = {'R', '1', 1, kind};
    in[23] = 1;
    in[27] = 1;
    in[31] = s->rx;
    uint8_t *data = in + DMI_VOICE_HEADER;
    int n = 0;
    switch (kind) {
    case DMI_VOICE_APPEND: data[0] = count; n = 1; break;
    case DMI_VOICE_CAPTION: data[2] = count; data[3] = 'A'; n = 4; break;
    case DMI_VOICE_PCM: n = DMI_AUDIO_FRAME_BYTES; break;
    case DMI_VOICE_DONE: data[2] = 1; n = 3; break;
    case DMI_VOICE_DRAIN: data[3] = count; n = 4; break;
    }
    return dmi_voice_receive(s, in, DMI_VOICE_HEADER + n);
}
static void reject(dmi_voice_session_t s, int kind, int count)
{
    assert(receive(&s, kind, count) == DMI_VOICE_GAP);
    assert(s.rx_error);
    int first = s.rx_error;
    assert(dmi_voice_receive(&s, NULL, 0) == DMI_VOICE_GAP && s.rx_error == first);
}
int main(void)
{
    uint8_t out[DMI_VOICE_MAX];
    dmi_voice_session_t s = {.epoch=1, .face=DMI_FACE_IDLE, .playback_window=4};
    dmi_voice_session_t wide = {.epoch=1, .face=DMI_FACE_SPEAKING, .playback_window=32,
                                .captions=true, .delivered=8};
    assert(!dmi_voice_progress(&wide,out,3,false));
    assert(dmi_voice_progress(&wide,out,4,false)==DMI_VOICE_HEADER+4);
    assert(wide.acknowledged==4 && !dmi_voice_progress(&wide,out,6,false));
    assert(dmi_voice_start_captions(&s,out,0,0,1,1) == DMI_VOICE_HEADER+5);
    assert(out[DMI_VOICE_HEADER+2] == 47);
    s.face=DMI_FACE_THINKING;
    uint8_t error[DMI_VOICE_HEADER + sizeof("NO_SPEECH")] = {'R','1',1,DMI_VOICE_ERROR};
    error[23]=error[27]=1;
    memcpy(error + DMI_VOICE_HEADER, "NO_SPEECH", sizeof("NO_SPEECH"));
    dmi_voice_session_t retry=s;
    assert(dmi_voice_receive(&retry,error,sizeof error-1)==DMI_VOICE_NO_SPEECH);
    assert(retry.face==DMI_FACE_ERROR);
    retry.face=DMI_FACE_IDLE;
    assert(dmi_voice_start_captions(&retry,out,0,0,1,1)>0 && retry.turn==2);
    assert(dmi_voice_receive(&retry,error,sizeof error-1)==DMI_VOICE_IGNORE);
    retry=s;
    assert(dmi_voice_receive(&retry,error,sizeof error)==DMI_VOICE_OK && retry.face==DMI_FACE_ERROR);
    retry=s;
    error[31]=1;
    assert(dmi_voice_receive(&retry,error,sizeof error-1)==DMI_VOICE_OK && retry.face==DMI_FACE_ERROR);
    retry=s;
    retry.rx=1;
    assert(dmi_voice_receive(&retry,error,sizeof error-1)==DMI_VOICE_OK && retry.face==DMI_FACE_ERROR);
    s.replied=true;
    s.rx=2;
    reject(s, DMI_VOICE_APPEND, 'X');
    assert(receive(&s, DMI_VOICE_CAPTION, 4)==DMI_VOICE_OK);
    assert(receive(&s,DMI_VOICE_PCM,0)==DMI_VOICE_PLAY);
    reject(s, DMI_VOICE_APPEND, 'X');
    reject(s, DMI_VOICE_DRAIN, 1);
    assert(dmi_voice_progress(&s,out,1,false)==0);
    assert(dmi_voice_progress(&s,out,2,false)<0);
    for(int i=1; i<4; ++i) assert(receive(&s,DMI_VOICE_PCM,0)==DMI_VOICE_PLAY);
    dmi_voice_session_t old=s;
    old.playback_window=0;
    reject(old,DMI_VOICE_APPEND,'X');
    reject(old,DMI_VOICE_DRAIN,4);
    assert(receive(&old,DMI_VOICE_DONE,0)==DMI_VOICE_OK);
    reject(s,DMI_VOICE_APPEND,0);
    assert(receive(&s,DMI_VOICE_APPEND,'X')==DMI_VOICE_OK);
    reject(s,DMI_VOICE_APPEND,'Y');
    reject(s,DMI_VOICE_DRAIN,4);
    assert(receive(&s,DMI_VOICE_CAPTION,1)==DMI_VOICE_OK);
    reject(s,DMI_VOICE_PCM,0);
    assert(dmi_voice_progress(&s,out,3,false)==DMI_VOICE_HEADER+4);
    assert(out[3]==DMI_VOICE_PROGRESS && out[DMI_VOICE_HEADER+3]==3);
    assert(dmi_voice_progress(&s,out,2,false)<0);
    assert(receive(&s,DMI_VOICE_PCM,0)==DMI_VOICE_PLAY);
    reject(s,DMI_VOICE_DONE,0);
    reject(s,DMI_VOICE_DRAIN,4);
    assert(receive(&s,DMI_VOICE_DRAIN,5)==DMI_VOICE_OK);
    reject(s,DMI_VOICE_APPEND,'X');
    reject(s,DMI_VOICE_DONE,0);
    assert(dmi_voice_progress(&s,out,4,true)<0);
    assert(dmi_voice_progress(&s,out,5,true)==DMI_VOICE_HEADER+4);
    assert(out[3]==DMI_VOICE_DRAINED && out[DMI_VOICE_HEADER+3]==5);
    assert(dmi_voice_progress(&s,out,5,true)==0);
    assert(receive(&s,DMI_VOICE_DONE,0)==DMI_VOICE_OK);
    assert(dmi_voice_start_captions(&s,out,0,0,1,1));
    assert(s.turn==2 && !s.delivered && !s.acknowledged && !s.drained && s.playback_window==4);
    dmi_voice_offline(&s);
    assert(!s.playback_window);
}
"""
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / "playout"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-Iinclude/audio",
                            "-DCONFIG_DMIS31_PLAYBACK_ACK_FRAMES=4",
                            "-Iinclude/voice/session", "-Iinclude/face/lcd",
                            "src/voice/session/voice_session.c", "-x", "c", "-", "-o", exe],
                           cwd=APP, input=body, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_host_matches_kconfig(self):
        subprocess.run([sys.executable, "-B", "scripts/voice_defaults.py", "--check"],
                       cwd=ROOT, check=True)

    def test_profile_applies_to_onset_endpoint_and_barge_in(self):
        body = r"""
#include <assert.h>
#include "voice_session.h"
int main(void)
{
    uint8_t frame[DMI_VOICE_MAX];
    int16_t quiet[DMI_VOICE_SAMPLES] = {0};
    int16_t signal[DMI_VOICE_SAMPLES], stereo[2*DMI_VOICE_SAMPLES], out[2*DMI_VOICE_SAMPLES] = {0};
    for (int i=0; i<DMI_VOICE_SAMPLES; ++i) {
        signal[i] = CONFIG_DMIS31_VAD_LEVEL + 1;
        stereo[2*i] = CONFIG_DMIS31_VAD_BARGE_LEVEL + 1;
        stereo[2*i+1] = 0;
    }
    dmi_voice_interrupt_t onset={0}, barge={0};
    dmi_voice_session_t s={.face=DMI_FACE_LISTENING, .epoch=1};
    for (int i=1; i<=CONFIG_DMIS31_VAD_VOICED; ++i) {
        assert(dmi_voice_onset(&onset, signal) == (i == CONFIG_DMIS31_VAD_VOICED));
        assert(dmi_voice_capture(&s,frame,signal));
        assert(!dmi_voice_endpoint(&s));
    }
    for (int i=1; i<=CONFIG_DMIS31_VAD_QUIET; ++i) {
        assert(dmi_voice_capture(&s,frame,quiet));
        assert(dmi_voice_endpoint(&s) == (i == CONFIG_DMIS31_VAD_QUIET));
    }
    int trigger=CONFIG_DMIS31_VAD_BARGE_GUARD + CONFIG_DMIS31_VAD_BARGE_VOICED - 1;
    for (int i=1; i<=trigger; ++i)
        assert(dmi_voice_interrupted(&barge,stereo,out) == (i == trigger));
    s.voiced=0;
    s.frames=CONFIG_DMIS31_VAD_NO_SPEECH-1;
    assert(!dmi_voice_endpoint(&s));
    ++s.frames;
    assert(dmi_voice_endpoint(&s));
}
"""
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / "endpoint"
            for values in ((111, 2, 7, 12, 1, 100, 2), (2100, 9, 49, 420, 18, 900, 8)):
                keys = ("LEVEL", "VOICED", "QUIET", "NO_SPEECH", "BARGE_GUARD",
                        "BARGE_LEVEL", "BARGE_VOICED")
                policy = [f"-DCONFIG_DMIS31_VAD_{k}={v}" for k, v in zip(keys, values)]
                subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", *policy, "-Iinclude/audio",
                                "-Iinclude/voice/session", "-Iinclude/face/lcd",
                                "src/voice/session/voice_session.c", "-x", "c", "-", "-o", exe],
                               cwd=APP, input=body, text=True, check=True)
                subprocess.run([exe], check=True)
