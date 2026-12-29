"""Exercise the TX release clock with the actual stream, retry and drain code."""
from pathlib import Path
import subprocess
import tempfile
import unittest

APP = Path(__file__).resolve().parents[1] / "apps/device_runtime"


class SpeakerClock(unittest.TestCase):
    def test_dma_clock_and_amplifier(self):
        src = (APP / "src/hardware/hw.c").read_text()
        hdr = (APP / "include/hardware/hw.h").read_text()
        start = hdr.index("struct hw_say_stats {")
        stats = hdr[start:hdr.index("};", start) + 2]
        start = src.index("static int stream_finish(")
        finish = src[start:src.index("\n#endif", src.index("static int play_block(", start))]
        stream = src[src.index("int hw_spk_stream("):src.index("int hw_codec_check(")]
        unit = r"""
#include <assert.h>
#include <errno.h>
#include <string.h>
#include "speaker_clock.h"
#define HAVE_I2S 1
#define BLOCK_FRAMES 160
#define CAP CONFIG_DMIS31_SPEAKER_BLOCKS
#define k_mutex_lock(...) ((void)0)
#define k_mutex_unlock(...) ((void)0)
#define k_mem_slab_num_used_get(...) CAP
#define atomic_get(p) (*(p))
#define audio_gain_init(...) ((void)0)
#define audio_gain_set(...) ((void)0)
#define audio_gain_apply(...) ((void)0)
#define codec_ctl(...) ((void)0)
#define i2s_dir_of(d) (d)
enum { I2S_DIR_RX = 1, AUDIO_DAI_DIR_TX = 2, AMP_BLOCKS = 3 };
typedef int audio_dai_dir_t;
typedef int atomic_t;
struct tts_stats { int unused; };
static bool i2s_ok = true, amp, stopped, fail_tail;
static unsigned queued[CAP], cursor, completed, reported, at_mute, failures;
static int stream_start(int dir) {
    assert(dir == AUDIO_DAI_DIR_TX);
    memset(queued, 0, sizeof queued);
    amp = true;
    stopped = false;
    return 0;
}
static void clocks_stop(void) { assert(!amp); stopped = true; }
static void hw_spk_amp(bool enable) {
    assert(!enable);
    at_mute = completed;
    amp = false;
}
static int tx_block(const int16_t *pcm) {
    if (pcm && failures) { failures--; return -EIO; }
    unsigned n = 0;
    while (pcm && n < BLOCK_FRAMES && pcm[n]) n++;
    completed += queued[cursor];
    queued[cursor] = n;
    cursor = (cursor + 1) % CAP;
    return 0;
}
static int silence(int n) {
    if (fail_tail && amp) return -EIO;
    while (n--) tx_block(NULL);
    return 0;
}
static void retire(unsigned n) {
    assert(amp && n);
    reported += n;
    assert(reported == completed);
}
static int feed(void *ctx, int16_t *out, int n) {
    unsigned *left = ctx;
    if (!n) return *left != 0;
    if (*left == BLOCK_FRAMES * 2 + 1 && n == BLOCK_FRAMES) {
        --*left; /* starvation inserts silence into the middle of the FIFO */
        return 0;
    }
    unsigned got = *left < (unsigned)n ? *left : (unsigned)n;
    *left -= got;
    for (unsigned i = 0; i < got; i++) out[i] = 1;
    return (int)got;
}
""" + stats + "\n" + finish + "\n" + stream + r"""
int main(void) {
    /* Reproduce a muted tail with one slab still outstanding. */
    int16_t pcm[BLOCK_FRAMES] = {1};
    stream_start(AUDIO_DAI_DIR_TX);
    tx_block(pcm);
    silence(CAP - 1);
    assert(!completed);
    silence(1);
    assert(completed == 1);
    struct hw_say_stats st;
    unsigned cases[] = {1, BLOCK_FRAMES * 2, 601 * BLOCK_FRAMES + 19,
                        600 * BLOCK_FRAMES + 1};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        completed = reported = 0;
        unsigned left = cases[i];
        assert(hw_spk_stream(feed, &left, NULL, &st, retire) == 0);
        assert(!left && !amp && stopped && reported == at_mute);
        assert(reported == st.samples && st.samples + st.empty_blocks == cases[i]);
        assert(st.empty_blocks == (i == 3));
    }
    completed = reported = 0;
    unsigned left = BLOCK_FRAMES;
    fail_tail = true;
    assert(hw_spk_stream(feed, &left, NULL, &st, retire) == -EIO);
    assert(!reported && !amp && stopped);
    fail_tail = false;
    failures = 2;
    left = BLOCK_FRAMES;
    assert(hw_spk_stream(feed, &left, NULL, &st, retire) == -EIO);
    assert(!reported && !amp && stopped);
    struct speaker_clock c = {.retired = retire};
    amp = true;
    assert(speaker_submitted(&c, CAP, 20, false));
    assert(speaker_submitted(&c, CAP, 0, false));
    assert(speaker_submitted(&c, CAP, 7, false));
    assert(!speaker_submitted(&c, CAP, 0, true));
    assert(!speaker_submitted(&c, CAP + 1, 0, false));
    assert(!reported && c.pending == 27);
    completed = 20;
    assert(speaker_submitted(&c, 2, 0, false));
    assert(reported == 20 && c.pending == 7);
    completed = 27;
    assert(speaker_submitted(&c, 0, 0, false));
    assert(reported == 27 && !c.pending);
    assert(speaker_submitted(&c, CAP, 0, true));
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "clock"
            for depth in (5, 7, 12):
                with self.subTest(depth=depth):
                    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                                    "-fsanitize=undefined", "-fno-sanitize-recover=all",
                                    f"-DCONFIG_DMIS31_SPEAKER_BLOCKS={depth}",
                                    "-I", str(APP / "include/hardware"), "-x", "c",
                                    "-", "-o", exe], text=True, input=unit, check=True)
                    subprocess.run([exe], check=True)
