"""The lab image must retain the exact LCD frames used by the demo."""
import lzma
from pathlib import Path
import re
import struct
import unittest
from unittest.mock import Mock

from scripts.demo_assets import compact, greeting


ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps/device_runtime"


def frames(source):
    head, data = source.split("static const uint8_t atlas[]={")
    atlas = bytes(map(int, re.findall(r"\d+", data)))
    rows = re.findall(r"\{([\d,]+)\}", head.split("uint32_t eyes")[1])
    index = [list(map(int, row.rstrip(",").split(","))) for row in rows]
    offsets = sorted({offset for row in index for offset in row})
    clips = {a: atlas[a:b] for a, b in zip(offsets, offsets[1:] + [len(atlas)])}
    return [[clips[offset] for offset in row] for row in index]


class RobotDemo(unittest.TestCase):
    def test_selected_frames_and_all_jaw_positions(self):
        with lzma.open(APP / "assets/lcd/lcd_atlas.h.xz", "rt") as stream:
            original = stream.read()
        before, after = frames(original), frames(compact(original))
        ids = (APP / "include/face/lcd/interaction.g.h").read_text()
        self.assertEqual(len(after), 134)
        for state in ("IDLE", "HAPPY", "THINKING", "CURIOUS", "CONFUSED", "SLEEPING"):
            number = int(re.search(rf"#define IX_STATE_{state} (\d+)", ids)[1])
            for base in (0, 64):
                self.assertEqual(before[base + number - 1], after[base + number - 1])
        self.assertEqual(before[128:], after[128:])
        self.assertEqual(after[1], after[0])

    def test_reject_invalid_interaction_definitions(self):
        ids = (APP / "include/face/lcd/interaction.g.h").read_text()
        idle = re.search(r"#define IX_STATE_IDLE (\d+)", ids)
        for invalid in (
            ids + "\n" + idle[0],
            ids.replace(idle[0], ""),
            re.sub(r"#define IX_STATE_HAPPY \d+", "#define IX_STATE_HAPPY " + idle[1], ids),
            ids.replace(idle[0], "#define IX_STATE_IDLE 0"),
        ):
            config = Mock()
            config.read_text.return_value = invalid
            with self.assertRaisesRegex(ValueError, "mapping|definition"):
                compact("", config)

    def test_pcm16_or_tone(self):
        self.assertNotIn("DEMO_VOICE", greeting(None))
        data = struct.pack("<hh", -1200, 32000) * 80
        self.assertIn("-1200,32000,", greeting(data))
        for invalid in (data[:-1], b"RIFF" + data, data * 201, data[:80]):
            with self.assertRaises(ValueError):
                greeting(invalid)
