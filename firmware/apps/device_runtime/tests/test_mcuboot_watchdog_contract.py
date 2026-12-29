#!/usr/bin/env python3
"""ESP32-S3 production runtime and provisioning layout contract."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / "apps" / "device_runtime"
PROVISIONER = ROOT / "apps" / "provisioner"


class RuntimeContractTests(unittest.TestCase):
    def test_all_ota_profiles_are_explicit_and_bootable(self):
        common = (RUNTIME / "prj.conf").read_text(encoding="utf-8")
        self.assertIn("CONFIG_BOOTLOADER_MCUBOOT=y", common)
        self.assertIn("CONFIG_WATCHDOG=y", common)
        self.assertEqual(5, len(list((RUNTIME / "profiles").glob("*/profile.conf"))))

    def test_runtime_consumes_board_private_ota_modules(self):
        cmake = (RUNTIME / "CMakeLists.txt").read_text(encoding="utf-8")
        for module in ("core", "transport", "provisioning"):
            self.assertIn(f"/apps/ota/{module}/", cmake)
        self.assertIn("project(otafleet_device_runtime)", cmake)

    def test_sysbuild_uses_runtime_name_and_board_watchdog(self):
        build = (ROOT / "scripts/build/esp32s3.sh").read_text()
        self.assertIn("-Ddevice_runtime_EXTRA_CONF_FILE", build)
        self.assertIn('"${DEVICE_RUNTIME_DIR}"', build)
        bootstrap = (ROOT / "scripts/build_target.sh").read_text()
        self.assertIn("watchdog-esp32s3", bootstrap)
        self.assertNotIn("-Dagent_", build)

    def test_unused_telemetry_application_is_absent(self):
        self.assertFalse((ROOT / "apps/telemetry_lvgl").exists())

    def test_provisioner_is_a_sibling_application(self):
        cmake = (PROVISIONER / "CMakeLists.txt").read_text()
        self.assertIn("../ota/core/core.cmake", cmake)
        self.assertIn("../ota/provisioning/module.cmake", cmake)
        self.assertFalse((ROOT / "apps/ota/provisioner").exists())

    def test_wifi_recovery_does_not_race_async_disconnect(self):
        source = (RUNTIME / "src" / "main.c").read_text(encoding="utf-8")
        start = source.index("static int reconnect_wifi(")
        end = source.index("\n}\n#endif", start)
        recovery = source[start:end]
        status = recovery.index("NET_REQUEST_WIFI_IFACE_STATUS")
        disconnect = recovery.index("NET_REQUEST_WIFI_DISCONNECT")
        reconnect = recovery.rindex("connect_wifi(iface, provisioning)")

        self.assertLess(status, disconnect)
        self.assertLess(disconnect, reconnect)
        self.assertIn("WIFI_STATE_DISCONNECTED", recovery)
        self.assertIn("WIFI_STATE_INACTIVE", recovery)
        self.assertIn("return -ETIMEDOUT", recovery)
        self.assertNotIn("result != 0 && result != -EALREADY", recovery)


if __name__ == "__main__":
    unittest.main(verbosity=2)
