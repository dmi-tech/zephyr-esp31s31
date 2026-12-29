"""Exercise the signed acceptance path with generated fixtures, never a real grant."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "apps/device_runtime"
spec = importlib.util.spec_from_file_location("dialogue_check", ROOT / "scripts/dialogue_check.py")
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


class AudioCheck(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name).resolve()
        self.plan = self.path / "plan.json"
        self.data = dict(target=hashlib.sha256(b"fixture").hexdigest(), version="9.8.7",
                         fixtures=["one.pcm", "two.pcm"], expires=600)
        for sign, name in zip((1, -1), self.data["fixtures"]):
            clip = self.path / name
            clip.write_bytes(struct.pack("<320h", *(sign * i for i in range(320))))
            clip.chmod(0o600)

    def generate(self, *, opt_in=False, **changes):
        self.plan.write_text(json.dumps({**self.data, **changes}))
        self.plan.chmod(0o600)
        return generator.generate(self.plan, "9.8.7", 100, acoustic=opt_in)

    def test_reject_bad_scope(self):
        for changes in (dict(expires=100), dict(expires=7301), dict(version="9.8.6"),
                        dict(target="123"), dict(fixtures=["one.pcm"]), dict(expectations=None),
                        dict(expectations=[{}]), dict(expectations=[{"input": []}] * 2),
                        dict(expectations=[{"input": ["X\r\nY"], "output": ["Y"]}] * 2),
                        dict(expectations=[{"input": ["a"], "output": [""]}] * 2),
                        dict(fixtures=["one.pcm", "../two.pcm"]), dict(extraneous=1),
                        dict(expect_pose_change=1), dict(expect_pose_change=None)):
            with self.subTest(keys=list(changes)), self.assertRaises(ValueError):
                self.generate(**changes)
        clip = self.path / "one.pcm"
        clip.chmod(0o644)
        with self.assertRaises(ValueError):
            self.generate()
        clip.chmod(0o600)
        clip.write_bytes(bytes(640))
        with self.assertRaises(ValueError):
            self.generate()
        clip.unlink()
        clip.symlink_to(self.path / "two.pcm")
        with self.assertRaises(ValueError):
            self.generate()

    def run_c(self, code):
        exe = self.path / "check"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", "-I", str(self.path),
                        "-I", str(APP / "include/application"), "-DCONFIG_DMIS31_AUDIO_CHECK=1",
                        "-x", "c", "-", "-o", str(exe), "-lcrypto", "-lm"],
                       check=True, input=code, text=True)
        subprocess.run([exe], cwd=self.path, check=True)

    def run_boundary(self, generated, body):
        for name in ("zephyr/kernel.h", "zephyr/sys/clock.h", "zephyr/app_version.h", "psa/crypto.h"):
            header = self.path / name
            header.parent.mkdir(parents=True, exist_ok=True)
            header.touch()
        self.assertNotIn(self.data["target"], generated)
        (self.path / "audio_check.g.h").write_text(generated)
        main = (APP / "src/application/companion_main.c").read_text()
        submit = main[main.index("static bool submit_mic("):main.index("static void wait_direction(")]
        self.run_c(r"""
#include <assert.h>
#include <time.h>
#include <stdio.h>
#include <errno.h>
#include <openssl/sha.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define APP_VERSION_STRING "9.8.7"
#define MSEC_PER_SEC 1000
#define CONFIG_DMIS31_AUDIO_CHECK_SECONDS 15
#define CONFIG_DMIS31_AUDIO_CHECK_DISPLAY_MS 100
#define CONFIG_DMIS31_VAD_VOICED 5
#define snprintk snprintf
#define SYS_CLOCK_REALTIME 0
#define atomic_get(a) (*(a))
#define atomic_set(a,x) (*(a)=(x))
#define atomic_clear(a) (*(a)=0)
#define atomic_inc(a) ((*(a))++)
#define PSA_SUCCESS 0
#define PSA_ALG_SHA_256 1
typedef int atomic_t;
static long ticks, now;
static long k_uptime_get(void) { return ticks; }
static int sys_clock_gettime(int clock, struct timespec *t) {
    assert(clock == SYS_CLOCK_REALTIME); t->tv_sec=now; return 0;
}
static int psa_hash_compute(int alg, const unsigned char *s, size_t n,
                            unsigned char *d, size_t cap, size_t *len) {
    assert(alg==PSA_ALG_SHA_256 && cap==SHA256_DIGEST_LENGTH);
    *len=cap; return SHA256(s,n,d) ? 0 : -1;
}
""" + (APP / "src/application/audio_check.c").read_text() + r"""
static int echoes;
int hw_check_echo(unsigned *score, bool (*stop)(void)) {
    assert(!stop()); ++echoes; *score=432; return 0;
}
static struct captured {int16_t mic[320];} capture;
static const char *audio_stage;
#define K_NO_WAIT 0
#define COUNT(x) ((void)0)
#define k_msgq_put(p, frame, delay) (*(p) = *(frame), 0)
""" + submit + body)

    def test_exit_precedes_shutdown_and_failed_end(self):
        self.run_boundary(self.generate(), r"""
int main(void) {
    int16_t pcm[320] = { INT16_MIN, INT16_MAX };
    check_audio_exit(CHECK_CLOSE, 0, 1001);
    now = 120;
    assert(check_audio_arm("fixture"));
    assert(submit_mic(pcm));
    check_audio_input(1, 1, 0, pcm, 320);
    check_audio_write(710);
    check_audio_exit(CHECK_WRITE, -11, 0);
    check_audio_end(false);
    check_audio_exit(CHECK_READ, -5, 0);
    check_audio_exit(CHECK_CLOSE, 0, 1001);
    check_audio_finish(NULL, 0, false);
    assert(strstr(check_audio_receipt(), "v4,4,0,0,1,1,"));
    assert(strstr(check_audio_receipt(), ",2,11,0,1,1,0,1,710,1,0,32768,32768,2,0,0,0,0,0,0\r\n"));
    assert(check_audio_needs_update());
    return 0;
}
""")

    def test_audio_boundary(self):
        generated = self.generate(expect_pose_change=True, expectations=[
            {"input": ["đếm", "hai"], "output": ["bốn", "4"]},
            {"input": ["ba"], "output": ["6"]}])
        self.run_boundary(generated, r"""
int main(void) {
    int16_t mic[320] = {23456};
    assert(!check_audio_receipt() && !check_audio_arm("fixture"));
    now=600;
    assert(!check_audio_arm("fixture"));
    now=120;
    assert(!check_audio_arm("wrong") && !check_audio_arm(NULL));
    assert(check_audio_arm("fixture") && !check_audio_arm("fixture"));
    for (int turn=0; turn<2; ++turn) {
        check_audio_write(12 - turn);
        check_audio_input(3 + turn, 5, 9, mic, 320);
        check_audio_end(true);
        assert(submit_mic(mic));
        for (int i=0; i<320; ++i) assert(capture.mic[i]==(turn ? -i : i));
        assert(submit_mic(mic));
        for (int i=0; i<320; ++i) assert(!capture.mic[i]);
        check_audio_played();
        check_audio_rendered(turn+1, turn, true, 12-turn, 22+turn);
        const char *input = turn ? "Ba?" : "Hai!";
        const char *answer = turn ? "6." : "bốn.";
        check_audio_text(false, (const uint8_t *)"baobab", 6);
        check_audio_text(true, (const uint8_t *)"46", 2);
        assert(!check.matched[0] && !check.matched[1]);
        for (int i=0; i<2; ++i) {
            check_audio_text(false,(const uint8_t *)input,strlen(input));
            check_audio_text(true,(const uint8_t *)answer,strlen(answer));
        }
        check_audio_ack(10 - turn);
        check_audio_drained(320, 0, 0, 0);
        assert(check_audio_next()==(turn==0));
    }
    check_audio_finish(NULL, 0, true);
    assert(!check_audio_active() && echoes==1 && !check_audio_arm("fixture"));
    assert(!strcmp(check_audio_receipt(),
        "X-DMI-Audio-Check: v4,0,0,0,4,4,2,640,0,2,1,2,2,432,0,23,12,2,2,1,0,0,0,2,2,2,4,12,5,9,23456,23456,0,0,0,0,10,3,3\r\n"));
    assert(!check_audio_needs_update());
    check.late=1;
    check_audio_finish(NULL,0,false);
    assert(check_audio_needs_update());
    check.late=0;
    check.poses=0;
    check_audio_finish(NULL,0,false);
    assert(check_audio_needs_update());
    check.poses=1;
    check.face_ms=check.caption_ms=CONFIG_DMIS31_AUDIO_CHECK_DISPLAY_MS-1;
    check_audio_finish(NULL,0,false);
    assert(!check_audio_needs_update());
    check.face_ms++;
    check_audio_finish(NULL,0,false);
    assert(check_audio_needs_update());
    check.face_ms--;
    check.caption_ms++;
    check_audio_finish(NULL,0,false);
    assert(check_audio_needs_update());
    assert(submit_mic(mic) && !memcmp(mic, capture.mic, sizeof(mic)));
    now=600;
    assert(!check_audio_receipt() && !check_audio_needs_update());
    check.active=1;
    check.turn=0;
    check_audio_cancel();
    assert(submit_mic(mic) && !capture.mic[0] && !capture.mic[1]);
    ticks=15000;
    assert(check_audio_expired());
    check_audio_finish("PLAY", -5, false);
    assert(!check_audio_active() && echoes==6);
}
""")

    def test_acoustic_boundary(self):
        notes = [[900, 1300, 2300, 1700, 2000], [1300, 1700, 2300, 900, 1500]]
        cfg = dict(notes=notes, tone_frames=8, gap_frames=8, amplitude=8000,
                   gain_limit=32, target_level=1900)
        rules = [{"input": ["test"], "output": ["ok"]}] * len(notes)
        for change in ({"acoustic": cfg, "expectations": rules}, {"opt_in": True, "expectations": rules},
                       {"opt_in": True, "acoustic": cfg}):
            with self.assertRaises(ValueError):
                self.generate(**change)
        for bad in (None, {}, dict(cfg, tone_frames=0), dict(cfg, gain_limit=True),
                    dict(cfg, notes=[notes[0]]*2), dict(cfg, notes=notes[1:]),
                    dict(cfg, notes=[notes[0], [700]*5]), dict(cfg, gap_frames=999),
                    dict(cfg, tone_frames=12, gap_frames=5)):
            with self.assertRaises(ValueError):
                self.generate(opt_in=True, acoustic=bad, expectations=rules)
        generated = self.generate(opt_in=True, acoustic=cfg, expectations=rules)
        self.assertNotIn("static const int16_t clip", generated)
        # Synthetic room delay and attenuation. The "mic" after the marker
        # deliberately differs from the private PCM used for the build.
        for turn in range(len(notes)):
            prompt = struct.pack("<320h", *([1357, -1357]*160))
            marked = generator.marked_pcm(cfg, turn, prompt)
            (self.path / str(turn)).write_bytes(bytes(214) + marked + bytes(426))
        # A periodic dropout breaks every adjacent pair. A partial marker
        # and a sustained tone must still be rejected, as must a wrong row.
        probe = generator.marked_pcm(cfg, 0, prompt)
        size = 2 * generator.PERIOD
        tone = size * cfg["tone_frames"]
        self.path.joinpath("dropouts").write_bytes(b"".join(
            bytes(size) if i % 2 and i * size < tone * len(notes[0])
            else probe[i*size:(i+1)*size] for i in range(len(probe) // size)))
        self.path.joinpath("missing").write_bytes(probe[:2*tone] + bytes(tone) + probe[3*tone:])
        self.path.joinpath("steady").write_bytes(probe[:tone]*len(notes[0]) + probe[len(notes[0])*tone:])
        # A short, strong, out-of-band disturbance on the first half of
        # each period must not drown out a complete marker on the other.
        def disturbed(wave):
            pulse = struct.pack("<160h", *([26000, -26000] * 80))
            return b"".join(pulse + wave[i+len(pulse):i+size] if i < len(notes[0])*tone
                            else wave[i:i+size] for i in range(0, len(wave), size))
        self.path.joinpath("burst").write_bytes(disturbed(probe))
        self.path.joinpath("incomplete").write_bytes(
            disturbed(self.path.joinpath("missing").read_bytes()))
        self.run_boundary(generated, r"""
static void play(const char *name, bool accept) {
    FILE *pcm=fopen(name,"rb");
    int16_t raw[320];
    int heard=0;
    assert(pcm);
    while (fread(raw,sizeof(raw),1,pcm)) {
        for (int i=0; i<320; ++i) raw[i]/=16;
        memset(&capture,0,sizeof(capture));
        assert(submit_mic(raw));
        for (int i=0; i<320; ++i) if (capture.mic[i]) {
            assert(accept && (raw[i]==84 || raw[i]==-84));
            assert(capture.mic[i]*raw[i]>0);
            ++heard;
        }
    }
    fclose(pcm);
    assert(heard==(accept ? 320 : 0));
}
int main(void) {
    now=110;
    assert(check_audio_arm("fixture"));
    int16_t raw[320]={30000};
    for (int i=0; i<100; ++i) assert(submit_mic(raw));
    play("1",false);
    assert(!check.offset);
    play("missing",false);
    play("incomplete",false);
    play("steady",false);
    assert(!check.offset);
    assert(progress.rx==1 && progress.varied==1 && !progress.marker && !progress.captured);
    assert(gate.best_prefix>=2 && gate.best_prefix<marker_notes);
    play("dropouts",true);
    assert(check.offset);
    memset(&gate, 0, sizeof gate);
    check.offset = 0;
    play("burst",true);
    assert(check.offset);
    for (int i=0; i<16; ++i) assert(submit_mic(raw));
    assert(check.offset==clips[0].samples && !capture.mic[0]);
    check_audio_sent(1);
    assert(check_audio_next());
    assert(!gate.best_prefix && !progress.last_peak && !progress.last_loud);
    play("0",false);
    assert(!check.offset);
    assert(progress.rx==3 && progress.varied==3 && progress.marker==1 && progress.sent==1);
    play("1",true);
    assert(check.offset);
    assert(progress.captured==3 && progress.marker==3 && gate.best_prefix==marker_notes);
    check_audio_onset(raw,320,2,false);
    assert(progress.evaluated==2 && progress.onset==0 && progress.sent==1);
    check_audio_onset(raw,320,CONFIG_DMIS31_VAD_VOICED,true);
    check_audio_sent(1);
    assert(!check_audio_next());
    check_audio_cancel();
    assert(submit_mic(raw) && !capture.mic[0]);
    check_audio_finish(NULL,0,false);
    const char *record=check_audio_receipt();
    assert(record && strstr(record,"X-DMI-Audio-Check: v5,")==record);
    assert(strstr(record,",3,3,3,3,2,2,3,5,5,5,5,30000\r\n"));
}
""")

    def test_third_clip_with_a_complete_marker_but_no_speech(self):
        cfg = dict(notes=[[900, 1300, 2300, 1700, 2000],
                          [1300, 1700, 2300, 900, 1500],
                          [1700, 900, 1500, 2300, 1300]],
                   tone_frames=8, gap_frames=8, amplitude=8000,
                   gain_limit=32, target_level=1900)
        generated = self.generate(opt_in=True, acoustic=cfg,
                                  fixtures=["one.pcm", "two.pcm", "one.pcm"],
                                  expectations=[{"input": ["test"], "output": ["ok"]}] * 3)
        for i in range(3):
            pcm = bytes(640) if i == 2 else (self.path / "one.pcm").read_bytes()
            (self.path / str(i)).write_bytes(generator.marked_pcm(cfg, i, pcm))
        self.run_boundary(generated, r"""
static void capture_clip(const char *file) {
    int16_t raw[CHECK_PERIOD];
    FILE *fp = fopen(file,"rb");
    assert(fp);
    while (fread(raw,sizeof raw,1,fp)) assert(submit_mic(raw));
    fclose(fp);
}
int main(void) {
    now=110;
    assert(check_audio_arm("fixture"));
    capture_clip("0");
    check_audio_sent(1);
    check_audio_end(true);
    assert(check_audio_next());
    capture_clip("1");
    check_audio_onset(capture.mic,CHECK_PERIOD,CONFIG_DMIS31_VAD_VOICED,true);
    check_audio_sent(1);
    check_audio_end(true);
    assert(check_audio_next());
    capture_clip("1");
    assert(progress.rx==7 && progress.marker==3 && !progress.last_loud);
    capture_clip("2");
    assert(progress.marker==7 && progress.captured==7 && progress.evaluated==2);
    check_audio_onset(capture.mic,CHECK_PERIOD,0,false);
    ticks=check.deadline;
    check_audio_finish(NULL,0,false);
    const char *record=check_audio_receipt();
    assert(record && strstr(record,"X-DMI-Audio-Check: v5,2,0,0,")==record);
    assert(strstr(record,",7,7,7,7,6,2,3,5,5,0,5,0\r\n"));
}
""")

    def test_tone_detection(self):
        hw = (APP / "src/hardware/hw.c").read_text()
        measure = hw[hw.index("static int echo_window("):]
        tone = (APP / "src/audio/audio.c").read_text()
        begin = tone.index("void audio_tone(")
        self.run_c(r"""
#include <assert.h>
#include <math.h>
#include <string.h>
#include <errno.h>
#include "audio_check.h"
#define BLOCK_FRAMES 160
#define CONFIG_DMIS31_CHECK_HZ 1000
#define CONFIG_DMIS31_CHECK_BLOCKS 16
#define CONFIG_DMIS31_CHECK_ATTEMPTS 2
#define CONFIG_DMIS31_CHECK_LEVEL 2048
#define AUDIO_RATE 16000
#define MIN(x,y) ((x)<(y)?(x):(y))
#define k_mutex_lock(a,b) ((void)0)
#define k_mutex_unlock(a) ((void)0)
#define AUDIO_DAI_DIR_TXRX 3
static bool i2s_ok = true, paused, playing;
static int attempts, pending=2;
#define k_mem_slab_num_used_get(a) pending
static int volume = 50, fault;
static bool stop(void) {return paused;}
static int stream_start(int dir) {assert(dir==3 && !playing); ++attempts; playing=true; return 0;}
static void stream_stop(int dir) {assert(dir==3); playing=false;}
static int16_t loop[BLOCK_FRAMES];
static int tx_block(const int16_t *s) {memcpy(loop,s,sizeof(loop)); return fault;}
static int rx_block(int16_t *s) {memcpy(s,loop,sizeof(loop)); return 0;}
""" + tone[begin:tone.index("\n}", begin)+2] + "\n" +
                   measure[:measure.index("#endif")] + r"""
int main(void) {
    unsigned score;
    assert(hw_check_echo(&score,stop)==0 && score>995 && score<=1000 && !playing);
    pending=1;
    assert(hw_check_echo(&score,stop)==-ENODATA && !score && !playing);
    pending=2;
    volume=0;
    assert(!hw_check_echo(&score,stop) && score==0 && !playing);
    fault=-EIO;
    attempts=0;
    assert(hw_check_echo(&score,stop)==-EIO && !score && !playing);
    assert(attempts==CONFIG_DMIS31_CHECK_ATTEMPTS);
    paused=true;
    assert(hw_check_echo(&score,stop)==-ECANCELED && !playing);
}
""")
