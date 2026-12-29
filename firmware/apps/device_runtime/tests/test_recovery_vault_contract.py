#!/usr/bin/env python3
"""ESP32-S3 immutable 16 MiB recovery-vault contract."""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
LAYOUT = ROOT / "apps/device_runtime/boards/esp32s3_devkitc_esp32s3_procpu_ota_layout.dtsi"


def partitions(text: str) -> dict[str, tuple[int, int]]:
    return {
        name: (int(offset, 16), int(size, 16))
        for name, offset, size in re.findall(
            r"([a-z0-9_]+):\s+partition@[0-9a-f]+\s*\{.*?"
            r"reg\s*=\s*<0x([0-9a-f]+)\s+0x([0-9a-f]+)>;",
            text,
            re.DOTALL,
        )
    }


class RecoveryVaultContractTests(unittest.TestCase):
    def test_ab_and_recovery_slots_have_equal_capacity(self):
        values = partitions(LAYOUT.read_text())
        self.assertEqual((0x020000, 0x4C0000), values["slot0_partition"])
        self.assertEqual((0x4E0000, 0x4C0000), values["slot1_partition"])
        self.assertEqual((0x9A0000, 0x4C0000), values["recovery_partition"])

    def test_state_partitions_are_isolated_and_non_overlapping(self):
        values = partitions(LAYOUT.read_text())
        self.assertEqual((0xFDF000, 0x1000), values["marker_partition"])
        self.assertEqual((0xFDD000, 0x1000), values["boot_health_a_partition"])
        self.assertEqual((0xFDE000, 0x1000), values["boot_health_b_partition"])
        ordered = sorted((o, o + s, n) for n, (o, s) in values.items())
        for (_, end, left), (start, _, right) in zip(ordered, ordered[1:]):
            self.assertLessEqual(end, start, f"{left} overlaps {right}")
        self.assertLessEqual(max(end for _, end, _ in ordered), 0x1000000)


if __name__ == "__main__":
    unittest.main(verbosity=2)
