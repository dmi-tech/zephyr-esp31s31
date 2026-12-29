"""Input boost must leave ambient, loud and disabled paths untouched."""
import subprocess
import tempfile
import unittest
from pathlib import Path


class InputLevel(unittest.TestCase):
    def test_calibrated_gain_limits(self):
        unit = r"""
#include <assert.h>
#include "mic_level.h"
static int16_t pcm[320];
static void fill(int v) {
    for (int i=0; i<320; ++i) pcm[i]=(i&1) ? v : -v;
}
int main(void) {
    struct mic_level level;
    fill(42);
    mic_level_begin(&level, pcm, 160);
    fill(65);
    mic_level_apply(&level, pcm, 320);
    assert(pcm[1]==65 && !level.gain);
    fill(140);
    mic_level_apply(&level, pcm, 320);
    assert(pcm[1]==(CONFIG_DMIS31_MIC_GAIN_MAX==1 ? 140 : 1199));
    assert(pcm[0]==-pcm[1]);
    fill(131);
    pcm[1]=INT16_MIN;
    pcm[31]=INT16_MAX;
    mic_level_apply(&level, pcm, 320);
    assert(pcm[1]==INT16_MIN && pcm[31]==INT16_MAX);
    fill(0);
    mic_level_apply(&level, pcm, 320);
    assert(!level.gain && !pcm[1]);
    mic_level_begin(&level, pcm, 160);
    fill(40);
    mic_level_apply(&level, pcm, 320);
    assert(pcm[1]==40*CONFIG_DMIS31_MIC_GAIN_MAX);
}
"""
        include = Path(__file__).resolve().parents[1] / "apps/device_runtime/include/audio"
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "gain"
            for maximum in (1, 12, 24):
                subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-I", include,
                                "-DCONFIG_DMIS31_MIC_GAIN_RISE=3",
                                "-DCONFIG_DMIS31_MIC_GAIN_TARGET=1200",
                                "-DCONFIG_DMIS31_MIC_NOISE_RATIO=25",
                                "-DCONFIG_DMIS31_VAD_LEVEL=320",
                                f"-DCONFIG_DMIS31_MIC_GAIN_MAX={maximum}",
                                "-x", "c", "-", "-o", exe], text=True, input=unit, check=True)
                subprocess.run([exe], check=True, timeout=5)
