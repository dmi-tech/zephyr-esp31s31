"""Mutations of generated trees exercise the same guard as release audits."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from scripts.check_pinmap import PROJECT, audit_driver_routes, match_drivers, routes


class Wiring(unittest.TestCase):
    def test_linked_and_configured_drivers_must_agree_in_both_directions(self):
        drivers = {"EXAMPLE": "example_init"}
        config = {"CONFIG_EXAMPLE=y"}
        self.assertEqual(match_drivers(config, {"example_init"}, drivers), {"EXAMPLE"})
        for flags, functions in [(set(), {"example_init"}), (config, {"unused"})]:
            with self.assertRaisesRegex(ValueError, "disagrees"):
                match_drivers(flags, functions, drivers)

    def test_board_contract_is_composed_without_mutating_the_default(self):
        default = routes([])
        mini = routes(["panel", "amplifier", "audio", "mini"])
        self.assertNotEqual(mini["mux"]["i2s0"], routes(["audio"])["mux"]["i2s0"])
        self.assertNotIn("uart2", mini["mux"])
        self.assertNotIn("eth", routes(["wifi"])["mux"])
        self.assertEqual(default, routes([]))

    def reject(self, before, after, reason):
        path = PROJECT / "build/dmis31/robot-turns/zephyr/zephyr.dts"
        if not path.is_file():
            self.skipTest("requires built robot-turns")
        original = path.read_text()
        self.assertIn(before, original)
        with TemporaryDirectory() as scratch:
            changed = Path(scratch) / "zephyr.dts"
            changed.write_text(original.replace(before, after, 1))
            with self.assertRaisesRegex(ValueError, reason):
                audit_driver_routes(changed, "robot-turns")

    def test_rmii_slot_change_on_same_pad(self):
        self.reject("0x4000000d", "0x4100000d", "pinmux mismatch")

    def test_external_reference_clock(self):
        anchor = 'phy-connection-type = "rmii";'
        self.reject(anchor, anchor + " ref-clk-output-gpios = < &gpio0 0xd 0x0 >;", "external reference")

    def test_gpio_collision_between_codec_and_display(self):
        self.reject("spk-en-gpios = < &gpio1 0x5", "spk-en-gpios = < &gpio1 0x3", "conflict")

    def test_phy_reset_polarity(self):
        self.reject("reset-gpios = < &gpio0 0xe 0x1", "reset-gpios = < &gpio0 0xe 0x0", "phy.reset")

    def test_i2s_direction_on_same_pad(self):
        self.reject("0xc866c", "0xc066c", "pinmux mismatch")

    def test_codec_bus_address(self):
        self.reject("reg = < 0x18 >;", "reg = < 0x19 >;", "es8311")

    def test_pwm_cannot_take_the_backlight_channel(self):
        self.reject("pwms = < &ledc0 0x1 ", "pwms = < &ledc0 0x0 ", "buzzer.pwms")

    def test_unexpected_can_transceiver(self):
        self.reject("phys = < &can_phy >;", "phys = < &phy >;", "twai0.phys")

    def test_led_strip_channel(self):
        self.reject("pulse-ios = < &rmt 0x0", "pulse-ios = < &rmt 0x1", "led_strip.pulse-ios")
