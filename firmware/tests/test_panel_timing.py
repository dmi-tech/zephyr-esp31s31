"""The display simulator must inherit timing without importing live credentials."""

from pathlib import Path
import runpy
import tempfile
import unittest


APP = Path(__file__).resolve().parents[1] / "apps/device_runtime"
panel = runpy.run_path(str(APP / "tests/host/robot/session/panel.py"))


class DisplayTiming(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        zephyr = self.build / "device_runtime/zephyr"
        zephyr.mkdir(parents=True)
        self.dts = zephyr / "zephyr.dts"
        self.config = zephyr / ".config"
        self.schedule = ["CONFIG_DMIS31_UI_POLL_MS=8", "CONFIG_LV_DEF_REFR_PERIOD=23",
                         "CONFIG_LV_Z_FLUSH_THREAD_PRIORITY=6", "CONFIG_MAIN_THREAD_PRIORITY=8",
                         "CONFIG_DMIS31_PLAYBACK_PREROLL=5", "CONFIG_DMIS31_AUDIO_THREAD_PRIORITY=2",
                         "CONFIG_DMIS31_SESSION_THREAD_PRIORITY=4", "CONFIG_DMIS31_OUTPUT_FRAMES=9",
                         "CONFIG_DMIS31_SPEAKER_BLOCKS=7"]
        self.config.write_text("\n".join([
            "CONFIG_ST7796S=y", "CONFIG_DMIS31_AUTO_UPDATE=y", "CONFIG_DMIS31_TURN_AUDIO=y",
            'CONFIG_UNRELATED="private"', *self.schedule,
        ]))
        self.dts.write_text("panel: display@0 { mipi-max-frequency = < 0x989680 >; };")

    def test_resolved_panel_values_only(self):
        self.assertEqual(panel["display_timing"](self.build), ("10000000", self.schedule))

    def test_refuse_ambiguous_or_excessive_clock(self):
        for tree in ("", self.dts.read_text() * 2,
                     self.dts.read_text().replace("0x989680", "99999999")):
            with self.subTest(tree=tree), self.assertRaises(ValueError):
                self.dts.write_text(tree)
                panel["display_timing"](self.build)

    def test_refuse_missing_or_ambiguous_schedule(self):
        config = self.config.read_text()
        for text in (config.replace("AUTO_UPDATE=y", "AUTO_UPDATE=n"),
                     config.replace(self.schedule[-2], ""),
                     config.replace(self.schedule[-1], ""),
                     config.replace("MS=8", "MS=8;data"), config + "\n" + self.schedule[0]):
            with self.assertRaises(ValueError):
                self.config.write_text(text)
                panel["display_timing"](self.build)
