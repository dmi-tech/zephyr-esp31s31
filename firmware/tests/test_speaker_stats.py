"""Replay 10 ms speaker starvation and recoveries through the real stream loop."""
from pathlib import Path
import subprocess
import tempfile
import unittest

APP = Path(__file__).resolve().parents[1] / "apps/device_runtime"


class SpeakerStats(unittest.TestCase):
    def test_starvation_recovery_partial_tail_and_error(self):
        src = (APP / "src/hardware/hw.c").read_text()
        loop = src[src.index("int hw_spk_stream("):src.index("int hw_codec_check(")]
        hdr = (APP / "include/hardware/hw.h").read_text()
        start = hdr.index("struct hw_say_stats {")
        stats = hdr[start:hdr.index("};", start) + 2]
        unit = r"""
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#define HAVE_I2S 1
#define BLOCK_FRAMES 160
#define k_mutex_lock(...) ((void)0)
#define k_mutex_unlock(...) ((void)0)
#define stream_start(...) 0
#define CONFIG_DMIS31_SPEAKER_BLOCKS 5
#include "speaker_clock.h"
#define stream_finish(...) 0
#define k_mem_slab_num_used_get(...) 0
#define atomic_get(p) (*(p))
#define audio_gain_init(...) ((void)0)
#define audio_gain_set(...) ((void)0)
#define audio_gain_apply(...) ((void)0)
typedef int atomic_t;
struct tts_stats { int unused; };
static int i2s_ok = 1, played, fail_at;
static int play_block(const int16_t *block) {
    ++played;
    if (played == fail_at) return -EIO;
    if (played == 3) assert(block[0] == 7 && block[BLOCK_FRAMES - 1] == 7);
    if (played == 5) assert(block[0] == 7 && block[BLOCK_FRAMES - 1] == 0);
    return played == 3;
}
static int feed(void *ctx, int16_t *out, int n) {
    int *next = ctx;
    const int frames[] = {-1, -1, BLOCK_FRAMES, -1, 14, 0};
    assert(*next < (int)(sizeof frames / sizeof frames[0]));
    int got = frames[*next];
    if (n == 0 || got > 0) ++*next;
    assert(got <= n);
    for (int i = 0; i < got; ++i) out[i] = 7;
    return got;
}
""" + stats + "\n" + loop + r"""
int main(void) {
    int pos = 0;
    struct hw_say_stats st;
    assert(hw_spk_stream(feed, &pos, NULL, &st, NULL) == 0);
    assert(played == 5 && st.samples == BLOCK_FRAMES + 14);
    assert(st.empty_blocks == 3 && st.longest_empty == 2 && st.late_blocks == 4);
    pos = played = 0;
    fail_at = 3;
    assert(hw_spk_stream(feed, &pos, NULL, &st, NULL) == -EIO);
    assert(st.empty_blocks == 2 && st.longest_empty == 2 && st.late_blocks == 2);
    const atomic_t stop = 1;
    assert(hw_spk_stream(feed, &pos, &stop, &st, NULL) == -ECANCELED);
    assert(!st.late_blocks && !st.empty_blocks && !st.longest_empty && !st.samples);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "speaker"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-I", str(APP / "include/hardware"), "-x", "c",
                            "-", "-o", exe], text=True, input=unit, check=True)
            subprocess.run([exe], timeout=5, check=True)
