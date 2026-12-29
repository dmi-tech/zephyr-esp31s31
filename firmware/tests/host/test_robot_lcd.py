"""Validate the shared layout before generating an LVGL header."""
import json
from pathlib import Path
import runpy
import unittest


ROOT = Path(__file__).resolve().parents[2]
LAYOUT = ROOT / "apps/device_runtime/assets/lcd/layout.json"
render = runpy.run_path(str(ROOT / "scripts/robot_lcd.py"))["render"]


class RobotLayout(unittest.TestCase):
    def test_same_generator_accepts_another_theme(self):
        style = json.loads(LAYOUT.read_bytes())
        base = render(json.dumps(style))
        style.update(ink="#FAFAFA", default_scale=0, caption_gutter=26)
        alternate = render(json.dumps(style))
        self.assertIn("#define LCD_INK 0xFAFAFA", alternate)
        self.assertNotEqual(base, alternate)

    def test_broken_theme_is_rejected(self):
        valid = json.loads(LAYOUT.read_bytes())
        for field, value in (("compact_gutter", -1), ("ink", "#010101"),
                             ("ink", "white"), ("refresh_ms", 0),
                             ("compact_trim", 15), ("default_scale", True),
                             ("audio_hold_ms", 999), ("unknown", 0)):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, field):
                render(json.dumps({**valid, field: value}))
        del valid["content_height"]
        with self.assertRaisesRegex(ValueError, "content_height"):
            render(json.dumps(valid))
        with self.assertRaisesRegex(ValueError, "ink"):
            render('{"ink": "black", "ink": "#F0F0F0"}')
