"""Drive the real stream lifecycle with DMA and codec faults on the host."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

APP = Path(__file__).resolve().parents[1] / "apps/device_runtime"

FAKES = r"""
#include "mic_period.h"
#include <assert.h>
#include <string.h>
#define IS_ENABLED(flag) (flag)
#define BUILD_ASSERT(cond) _Static_assert(cond, #cond)
#define CONFIG_DMIS31_MIC_RETRY_MS 1
#define CONFIG_DMIS31_MIC_START_RETRIES 1
#define N_BLOCKS 4
#define CONFIG_DMIS31_SPEAKER_BLOCKS 5
#include "speaker_clock.h"
#define k_mem_slab_num_used_get(slab) 0
#define DIV_ROUND_UP(n,d) (((n)+(d)-1)/(d))
#define MSEC_PER_SEC 1000
#define AUDIO_RATE 100
#define VAD_FRAME 2
#define BLOCK_FRAMES 1
#define MIC_SETTLE_BLOCKS 2
#define printk(...) ((void)0)
typedef enum { AUDIO_DAI_DIR_TX=1, AUDIO_DAI_DIR_RX, AUDIO_DAI_DIR_TXRX } audio_dai_dir_t;
enum i2s_dir { I2S_DIR_BOTH=1, I2S_DIR_TX, I2S_DIR_RX };
enum trigger { I2S_TRIGGER_DROP, I2S_TRIGGER_START, I2S_TRIGGER_DRAIN };
typedef int atomic_t;
struct device { int unused; };
static const struct device *i2s, *codec;
static int up, down, mic_hpf, mic_nr, nr_db;
static enum i2s_dir active;
static bool amp, fault_tx, fail_codec;
static int writes, received, fail_rx, starts, drops;
static int atomic_get(const atomic_t *a) { return *a; }
static void k_msleep(int ms) { (void)ms; }
static void hw_spk_amp(bool on) { amp = on; }
static void denoise_init(int *state, int db) { (void)state; (void)db; }
static int codec_reg(int a, int b) { (void)a; (void)b; assert(active); return 0; }
static int audio_codec_start(const struct device *dev, audio_dai_dir_t dir)
{
    (void)dev; (void)dir;
    if (fail_codec) { fail_codec = false; return -EIO; }
    return 0;
}
static int audio_codec_stop(const struct device *dev, audio_dai_dir_t dir)
{ (void)dev; (void)dir; return 0; }
static int i2s_trigger(const struct device *dev, enum i2s_dir dir, enum trigger action)
{
    (void)dev;
    if (action == I2S_TRIGGER_START) {
        assert(!active);
        active = dir;
        starts++;
    } else {
        assert(!active || active == dir);
        if (active && action == I2S_TRIGGER_DROP) drops++;
        active = 0;
    }
    return 0;
}
static int tx_block(const int16_t *pcm)
{
    (void)pcm;
    assert(active != I2S_DIR_RX);
    writes++;
    return fault_tx && active == I2S_DIR_BOTH ? -EIO : 0;
}
static int rx_block(int16_t *pcm)
{
    if (!active) return -EAGAIN;
    assert(active != I2S_DIR_TX);
    if (++received == fail_rx) return -EIO;
    if (pcm) *pcm = received;
    return 0;
}
"""

SCENARIO = r"""
static void play(void)
{
    assert(stream_start(AUDIO_DAI_DIR_TX) == 0 && amp && active == I2S_DIR_TX);
    assert(tx_block(NULL) == 0);
    stream_stop(AUDIO_DAI_DIR_TX);
    assert(!amp && !active);
}
int main(void)
{
    const char *stage = NULL;
    int16_t frame[VAD_FRAME];
    atomic_t stop = 0;
    play();
    int baseline = writes;
    fault_tx = true;
    int rc = mic_frame(frame, true, &stop, &stage);
    if (CONFIG_DMIS31_MIC_RX_ONLY) {
        assert(!rc && !amp && active == I2S_DIR_RX && writes == baseline);
        assert(frame[0] == MIC_SETTLE_BLOCKS + 1 && frame[1] == received);
        assert(!mic_frame(frame, false, &stop, &stage));
        stream_stop(AUDIO_DAI_DIR_RX);
        assert(!active && writes == baseline);
        play();
        baseline = writes;
        /* Cold codec, a control retry and one RX fault must not arm TX DMA. */
        analog_on = false;
        fail_codec = true;
        fail_rx = received + 1;
        int before = starts;
        assert(!mic_frame(frame, true, &stop, &stage));
        assert(starts == before + 2 && !fail_codec && !amp);
        before = starts;
        fail_rx = received + 2;
        assert(mic_frame(frame, false, &stop, &stage) == -EIO);
        assert(!strcmp(stage, "MIC RX") && starts == before && !active);
        assert(!mic_frame(frame, true, &stop, &stage));
        stop = 1;
        assert(mic_frame(frame, false, &stop, &stage) == -ECANCELED);
        assert(!active && !amp && writes == baseline && drops >= 3);
    } else {
        assert(rc == -EIO && !strcmp(stage, "WARM TX") && !active);
        assert(writes > baseline && drops == 2);
    }
    fault_tx = false;
    play();
    baseline = writes;
    assert(!stream_start(AUDIO_DAI_DIR_TXRX) && active == I2S_DIR_BOTH);
    assert(amp && writes > baseline);
    stream_stop(AUDIO_DAI_DIR_TXRX);
    assert(!active && !amp);
    return 0;
}
"""


class MicClock(unittest.TestCase):
    def test_turns_and_duplex(self):
        hw = (APP / "src/hardware/hw.c").read_text()
        stream = hw[hw.index("static audio_dai_dir_t cur_dir;"):
                    hw.index("/* Queues one block for the speaker")]
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "mic-clock"
            for mode in (0, 1):
                with self.subTest(receive_only=mode):
                    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall",
                                    "-Wextra", "-Werror", "-I", str(APP / "include/hardware"),
                                    f"-DCONFIG_DMIS31_MIC_RX_ONLY={mode}",
                                    "-x", "c", "-", "-o", str(exe)],
                                   input=FAKES + stream + SCENARIO, text=True, check=True)
                    subprocess.run([exe], cwd=tmp, check=True)
