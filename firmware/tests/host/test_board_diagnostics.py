"""PC-only coverage of the no-microphone build. No UART or network I/O."""

import json
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps/device_runtime"
sys.path.insert(0, str(ROOT / "scripts"))
import diagnostic_config
import diagnostic_layout
import firmware_catalog
import package_dmis31

sys.path.pop(0)


class Diagnostics(unittest.TestCase):
    def setUp(self):
        self.profile = (
            APP / "profiles/board-diagnostics/diagnostics.json"
        ).read_bytes()

    def test_direct_image_only(self):
        rows = firmware_catalog.validate(
            json.loads(firmware_catalog.CATALOG.read_bytes())
        )
        (row,) = [entry for entry in rows if entry["profile"] == "board-diagnostics"]
        self.assertEqual(row["target"], "dmis31-robot")
        with self.assertRaisesRegex(ValueError, "unsupported"):
            firmware_catalog.expected_route(dict(row, target="dmis31-ota"))
        with self.assertRaisesRegex(ValueError, "registered OTA"):
            package_dmis31.package(ROOT / row["output"], None, None)

    def test_config_rejects_secrets_public_addresses_and_overrides(self):
        ip = "CONFIG_DMIS31_LAB_IPV4="
        offset = "CONFIG_DMIS31_LAB_PROFILE_OFFSET="
        diagnostic_config.check_extra(offset + "0x1000\n" + ip + '"10.1.2.99"')
        diagnostic_config.check_extra(ip + '""')
        for bad in (
            "",
            "CONFIG_I2S=y",
            "CONFIG_DMIS31_LOCAL_WAKE_IDLE=y",
            'CONFIG_WIFI_SSID="bad"',
            ip + '"127.0.0.1"',
            ip + '"192.168.1.0"',
            ip + '"192.168.1.255"',
            ip + '"1.1.1.1"',
            ip + '"10.1.2.999"',
            offset + "0x18",
            offset + "0x0000\n" + offset + "0x1000",
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                diagnostic_config.check_extra(bad)

    def test_timing_and_labels_are_validated(self):
        original = diagnostic_layout.render(self.profile)
        other = json.loads(self.profile)
        other["timing"]["sample_ms"] = 250
        other["labels"]["scope"] = "Board only"
        self.assertNotEqual(original, diagnostic_layout.render(json.dumps(other)))
        for group, key, bad in [
            ("timing", "sample_ms", 0),
            ("timing", "report_ms", False),
            ("colors", "ok", "green"),
            ("display", "brightness_pct", 101),
            ("states", "NO_LINK", ""),
            ("labels", "title", 'bad"'),
        ]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                other = json.loads(self.profile)
                other[group][key] = bad
                diagnostic_layout.render(json.dumps(other))
        other = json.loads(self.profile)
        del other["states"]["EXPIRED"]
        with self.assertRaises(ValueError):
            diagnostic_layout.render(json.dumps(other))

    def test_rtc_ca_and_independent_network_status(self):
        with TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "diagnostics.g.h").write_text(diagnostic_layout.render(self.profile))
            subprocess.run(
                [
                    "cc",
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    directory,
                    "-I",
                    str(APP / "include/application"),
                    "-x",
                    "c",
                    "-",
                    "-o",
                    str(tmp / "test"),
                ],
                input=r"""
#include <assert.h>
#include <string.h>
#include "diagnostic_status.h"
int main(void) {
    uint64_t left = diagnostic_date(2024, 2, 29, 23, 59, 59);
    uint64_t right = diagnostic_date(2024, 3, 1, 0, 0, 0);
    assert(left && right > left);
    assert(!diagnostic_date(2026, 2, 29, 0, 0, 0));
    assert(!diagnostic_date(2026, 13, 1, 0, 0, 0));
    assert(!diagnostic_date(2026, 1, 1, 24, 0, 0));
    assert(diagnostic_ca(0, left, right) == NEED_TIME);
    assert(diagnostic_ca(left - 1, left, right) == NOT_YET_VALID);
    assert(diagnostic_ca(left, left, right) == OK);
    assert(diagnostic_ca(right, left, right) == OK);
    assert(diagnostic_ca(right + 1, left, right) == EXPIRED);
    assert(diagnostic_ca(right, right, left) == BAD_FORMAT);
    assert(diagnostic_ip(false, true, true, UNCHECKED, false) == NO_LINK);
    assert(diagnostic_ip(true, false, false, UNCHECKED, false) == WAIT_DHCP);
    assert(diagnostic_ip(true, false, true, UNCHECKED, false) == PROBING);
    assert(diagnostic_ip(true, true, true, CONFLICT, false) == CONFLICT);
    assert(diagnostic_ip(true, true, true, ACD_FAILED, true) == ACD_FAILED);
    assert(diagnostic_ip(true, true, true, BAD_ADDRESS, false) == BAD_ADDRESS);
    assert(diagnostic_ip(true, false, true, UNCHECKED, true) == TIMEOUT_IP);
    assert(diagnostic_ip(true, true, false, UNCHECKED, true) == OK);
    for (int i = UNCHECKED; i <= CHECK_CRYPTO; i++) assert(strlen(diagnostic_name(i)));
    assert(!strcmp(diagnostic_name(-1), "UNKNOWN"));
    return 0;
}
""",
                text=True,
                check=True,
            )
            subprocess.run([tmp / "test"], check=True)
