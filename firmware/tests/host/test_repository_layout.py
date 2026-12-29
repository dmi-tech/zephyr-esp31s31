#!/usr/bin/env python3
"""Repository ownership and OTA module boundary contract."""

import os
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]
OWN_BOARD = "esp32s31"
PREDECESSOR = "esp32s3"
BOARD_NAMES = {OWN_BOARD, PREDECESSOR, "imx93", "mcxn947", "pse84", "stm32h573ri"}

# Twister writes disposable native-sim output inside the firmware checkout.
# Generated output may contain symlinks and is not board source ownership.
IGNORED_TREES = {".git", "build", "node_modules", "dist", "__pycache__", "twister-out"}


def source_paths(root: Path):
    """Yield source-tree entries without descending into generated trees."""
    for current, directories, filenames in os.walk(
        root, topdown=True, followlinks=False
    ):
        current_path = Path(current)
        retained = []
        for directory in directories:
            child = current_path / directory
            if directory in IGNORED_TREES or directory.startswith("twister-out."):
                continue
            yield child
            if not child.is_symlink():
                retained.append(directory)
        directories[:] = retained
        for filename in filenames:
            yield current_path / filename


class RepositoryLayoutTests(unittest.TestCase):
    def test_voice_session_is_shared_by_host_and_device(self):
        runtime = ROOT / "apps/device_runtime"
        for tree, extension in (("include", "h"), ("src", "c")):
            voice = runtime / tree / "voice"
            self.assertFalse((voice / "r1").exists())
            self.assertTrue((voice / "session" / f"voice_session.{extension}").is_file())
            for path in voice.rglob(f"*.{extension}"):
                self.assertNotRegex(path.read_text(), r"\b(?:r1_|R1_)|voice/r1/")
        for cfg in (runtime / "config").glob("*.cmake"):
            self.assertNotIn("voice/r1", cfg.read_text())

    def test_one_apps_root_and_explicit_executables(self):
        self.assertFalse((ROOT / "shared").exists())
        self.assertFalse((ROOT / "apps" / "common").exists())
        self.assertFalse((ROOT / "app").exists())
        self.assertTrue((ROOT / "apps" / "device_runtime" / "CMakeLists.txt").is_file())
        self.assertFalse((ROOT / "apps" / "telemetry_lvgl").exists())
        self.assertTrue((ROOT / "apps" / "provisioner" / "CMakeLists.txt").is_file())
        self.assertTrue((ROOT / "scripts" / "provision.sh").is_file())

    def test_apps_root_contains_only_intentional_components(self):
        actual = {path.name for path in (ROOT / "apps").iterdir() if path.is_dir()}
        self.assertEqual({"device_runtime", "ota", "provisioner", "web_browser", "web_fw"}, actual)

    def test_device_runtime_is_grouped_by_responsibility(self):
        runtime = ROOT / "apps" / "device_runtime"
        include = runtime / "include"
        source = runtime / "src"

        robot = {"application", "audio", "behavior", "display", "face", "hardware",
                 "network", "storage", "story", "vision", "voice"}
        self.assertFalse((include / "otafleet").exists())
        self.assertEqual(
            robot | {"boot", "image", "network", "profile", "rollback"},
            {path.name for path in include.iterdir() if path.is_dir()},
        )
        self.assertEqual(
            robot | {"application", "boot", "image", "network", "profile", "recovery", "rollback"},
            {path.name for path in source.iterdir() if path.is_dir()},
        )
        self.assertEqual(
            {"main.c"},
            {
                path.name
                for path in source.iterdir()
                if path.is_file() and path.suffix in {".c", ".cpp"}
            },
        )
        self.assertEqual([], list(source.rglob("*.h")))
        self.assertEqual([], list(include.rglob("*.c")) + list(include.rglob("*.cpp")))

        for directory in (path for path in include.iterdir() if path.is_dir()):
            self.assertTrue(list(directory.rglob("*.h")), str(directory))
        for directory in (path for path in source.iterdir() if path.is_dir()):
            self.assertTrue(
                list(directory.rglob("*.c")) + list(directory.rglob("*.cpp")),
                str(directory),
            )

    def test_firmware_apps_have_explicit_interfaces_and_sources(self):
        for name in ("web_fw",):
            app = ROOT / "apps" / name
            self.assertTrue((app / "README.md").is_file(), name)
            self.assertTrue(list((app / "include").rglob("*.h")), name)
            self.assertTrue(list((app / "src").rglob("*.c")), name)
            self.assertEqual([], list((app / "src").rglob("*.h")), name)
            self.assertEqual([], list(app.glob("*.c")), name)
            self.assertEqual([], list(app.glob("*.h")), name)
        self.assertTrue((ROOT / "apps" / "web_fw" / "linker" / "http_sections.ld").is_file())

    def test_device_runtime_is_the_only_product_firmware_root(self):
        runtime = ROOT / "apps" / "device_runtime"
        self.assertTrue((runtime / "prj.conf").is_file())
        self.assertTrue((runtime / "boards").is_dir())
        self.assertFalse((ROOT / "apps/telemetry_lvgl").exists())

    def test_runtime_matches_wifi_dashboard_hardware(self):
        runtime = ROOT / "apps" / "device_runtime"
        self.assertFalse((runtime / "src" / "network" / "ota_network_identity.c").exists())
        self.assertFalse((runtime / "src" / "profile" / "profile_display.c").exists())
        self.assertFalse((runtime / "src" / "profile" / "profile_neutron.cpp").exists())

        kconfig = (runtime / "config/Kconfig.otafleet").read_text(encoding="utf-8")
        for unsupported in (
            "OTAFLEET_PROFILE_INDUSTRIAL_IO",
            "OTAFLEET_PROFILE_GPIO_IO",
            "OTAFLEET_PROFILE_CAN",
            "OTAFLEET_PROFILE_RS485",
            "OTAFLEET_PROFILE_STORAGE",
            "OTAFLEET_PROFILE_SENSORS",
            "OTAFLEET_PROFILE_RTC",
            "OTAFLEET_PROFILE_EXPANSION_BUSES",
            "OTAFLEET_PROFILE_DISPLAY_LVGL",
            "OTAFLEET_PROFILE_CAMERA",
            "OTAFLEET_PROFILE_AUDIO",
            "OTAFLEET_PROFILE_NPU",
            "OTAFLEET_RELAY_WORKLOAD",
        ):
            self.assertNotIn(unsupported, kconfig)

        source = "\n".join(
            path.read_text(encoding="utf-8", errors="ignore")
            for path in (runtime / "src").rglob("*")
            if path.is_file()
        )
        self.assertNotIn("relay_workload_", source)
        self.assertNotIn("otafleet_profile_initialize_rtc", source)

    def test_dashboard_health_uses_one_named_loopback_endpoint(self):
        dashboard_header = (
            ROOT / "apps" / "web_fw" / "include" / "dashboard"
            / "dashboard_policy.h"
        ).read_text(encoding="utf-8")
        health_client = (
            ROOT / "apps" / "device_runtime" / "src" / "application"
            / "dashboard_application.c"
        ).read_text(encoding="utf-8")
        health_server = (
            ROOT / "apps" / "web_fw" / "src" / "http" / "web_app.c"
        ).read_text(encoding="utf-8")

        self.assertIn("OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS",
                      dashboard_header)
        self.assertNotIn('"127.0.0.1"', health_client)
        self.assertNotIn('"127.0.0.1"', health_server)
        self.assertIn("OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS",
                      health_client)
        self.assertIn("OTAFLEET_DASHBOARD_HEALTH_LOOPBACK_ADDRESS",
                      health_server)

    def test_runtime_large_buffers_follow_the_board_memory_policy(self):
        runtime = ROOT / "apps/device_runtime"
        audio = (runtime / "src/application/companion_main.c").read_text()
        self.assertIn('section(".ext_ram.bss")', audio)
        self.assertIn("} d PSRAM;", audio)
        self.assertIn("CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_NET_ALLOC=y",
                      (runtime / "config/robot_network.conf").read_text())
        conf = (runtime / "config/robot_talk.conf").read_text()
        self.assertIn("CONFIG_MBEDTLS_HEAP_CUSTOM_SECTION=y", (runtime / "config/robot_tls.conf").read_text())
        self.assertIn("CONFIG_LV_Z_MEMORY_POOL_CUSTOM_SECTION=y", conf)

    def test_legacy_runtime_large_buffers_follow_the_board_memory_policy(self):
        runtime = ROOT / "apps" / "device_runtime"
        kconfig = (runtime / "config/Kconfig.otafleet").read_text(encoding="utf-8")
        configuration = (runtime / "prj.conf").read_text(encoding="utf-8")
        board_config = (
            runtime / "boards" / "esp32s3_devkitc_esp32s3_procpu.conf"
        ).read_text(encoding="utf-8")
        main = (runtime / "src" / "main.c").read_text(encoding="utf-8")
        transport = (
            ROOT / "apps" / "ota" / "transport" / "src" / "ota_transport.c"
        ).read_text(encoding="utf-8")

        self.assertIn("OTAFLEET_RUNTIME_LARGE_BUFFERS_IN_EXTERNAL_RAM", kconfig)
        self.assertIn("OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION", kconfig)
        self.assertIn(
            "CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFERS_IN_EXTERNAL_RAM=y",
            board_config,
        )
        self.assertIn(
            'CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION=".ext_ram.bss"',
            board_config,
        )
        self.assertIn("CONFIG_MBEDTLS_HEAP_CUSTOM_SECTION=y", configuration)
        self.assertIn(
            "command_response[COMMAND_RESPONSE_SIZE] OTAFLEET_RUNTIME_LARGE_BUFFER",
            main,
        )
        self.assertIn(
            "otafleet_ota_command_page page OTAFLEET_RUNTIME_LARGE_BUFFER",
            main,
        )
        self.assertIn("CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION", transport)
        self.assertNotIn("OTAFLEET_OTA_RELAY_MEMORY_REGION", kconfig + board_config + transport)

    def test_web_ui_never_ships_fake_device_or_gateway_data(self):
        web_root = ROOT / "apps" / "web_browser"
        source = "\n".join(
            path.read_text(encoding="utf-8", errors="ignore")
            for path in (web_root / "src").rglob("*")
            if path.is_file()
        )

        self.assertFalse((web_root / "src" / "public" / "device-config.json").exists())
        self.assertNotIn("FALLBACK_DEVICE_CONFIG", source)
        self.assertNotIn("FALLBACK_GATEWAY_CONFIG", source)
        self.assertNotIn("Sample WiFi networks", source)
        self.assertIn("board-provided update API", source)

    def test_wifi_setup_policy_uses_bounded_form_copies(self):
        source = (
            ROOT / "apps" / "device_runtime" / "src" / "network"
            / "ota_wifi_setup_policy.c"
        ).read_text(encoding="utf-8")

        self.assertNotIn("strcpy(", source)
        self.assertIn("static int copy_form_field(", source)
        self.assertIn("source_length == destination_size", source)
        self.assertIn("return -ENOSPC;", source)
        self.assertIn(
            "copy_form_field(form->profile.ssid, sizeof(form->profile.ssid)",
            source,
        )

    def test_app_and_ota_paths_belong_to_this_board(self):
        foreign_boards = BOARD_NAMES - {OWN_BOARD, PREDECESSOR}
        unexpected = []

        for source_root in (
            ROOT / "apps", ROOT / "patches", ROOT / "scripts", ROOT / "tests"
        ):
            if not source_root.exists():
                continue
            for path in source_paths(source_root):
                if any(part in {".git", "build", "node_modules", "__pycache__"}
                       for part in path.parts):
                    continue
                normalized_name = path.name.lower().replace("-", "").replace("_", "")
                for board in foreign_boards:
                    normalized_board = board.replace("-", "").replace("_", "")
                    if normalized_board in normalized_name:
                        unexpected.append(str(path.relative_to(ROOT)))

        self.assertEqual([], sorted(set(unexpected)))

    def test_ota_modules_are_explicit(self):
        ota = ROOT / "apps" / "ota"
        for name in ("core", "dns", "integration", "provisioning", "tls", "transport"):
            self.assertTrue((ota / name).is_dir(), name)
        self.assertFalse((ota / "device_runtime").exists())
        self.assertFalse((ota / "provisioner").exists())

    def test_every_ota_module_has_real_include_and_src(self):
        ota = ROOT / "apps" / "ota"

        for name in ("core", "dns", "integration", "provisioning", "tls", "transport"):
            module = ota / name
            include = module / "include"
            source = module / "src"
            self.assertTrue(include.is_dir(), f"{name}/include")
            self.assertTrue(source.is_dir(), f"{name}/src")
            self.assertTrue(list(include.rglob("*.h")), f"{name}: no headers")
            self.assertTrue(
                list(source.rglob("*.c")) + list(source.rglob("*.cpp")),
                f"{name}: no implementation",
            )
            self.assertFalse((include / "otafleet").exists(), f"{name}: redundant namespace")
            self.assertEqual([], list(source.rglob("*.h")), f"{name}: headers belong in include")

    def test_cmake_module_paths_exist(self):
        ota = ROOT / "apps" / "ota"
        pattern = re.compile(r"\\$\\{CMAKE_CURRENT_FUNCTION_LIST_DIR\\}/([^\"$\\n]+)")
        missing = []

        for cmake in ota.rglob("*.cmake"):
            for relative in pattern.findall(cmake.read_text(encoding="utf-8")):
                candidate = (cmake.parent / relative).resolve()
                if not candidate.exists():
                    missing.append(f"{cmake.relative_to(ROOT)} -> {relative}")

        self.assertEqual([], missing)

    def test_manual_trials_require_validated_session_and_input(self):
        source = (ROOT / "apps/device_runtime/src/application/companion_main.c").read_text()
        # Only the signed automatic profile has a separate mic-off health check.
        before, idle = source.split("static void confirm_dialogue(void)")
        self.assertTrue(before.rsplit("#", 1)[1].startswith("ifdef CONFIG_DMIS31_AUTO_UPDATE\n"))
        idle, after = idle.split("static void session_task(", 1)
        self.assertEqual(idle.count("boot_write_img_confirmed()"), 1)
        self.assertNotIn("begin_io(", idle)
        self.assertNotIn("boot_write_img_confirmed()", after)
        source = before
        receive = source.index("dmi_voice_receive(s, d.rx, n) != DMI_VOICE_OK")
        capture = source.index("k_msgq_get(&capture", receive)
        confirm = source.index("boot_write_img_confirmed()", capture)
        self.assertEqual(source.count("boot_write_img_confirmed()"), 1)
        self.assertLess(receive, capture)
        self.assertLess(capture, confirm)
        hw = (ROOT / "apps/device_runtime/src/hardware/hw.c").read_text().split("int hw_duplex(")[1]
        self.assertLess(hw.index("rx_block(mic + BLOCK_FRAMES)"), hw.index("period(mic, out, continuous)"))
        self.assertIn("if (!boot_is_img_confirmed()) sys_reboot", after)

    def test_external_application_requires_full_lifecycle_contract(self):
        cmake = (ROOT / "apps/device_runtime/config/device_runtime.s3.cmake.disabled").read_text(
            encoding="utf-8"
        )

        for hook in (
            "otafleet_business_application_start",
            "otafleet_business_application_is_healthy",
            "otafleet_business_application_health_vote_available",
        ):
            self.assertIn(f'"{hook}"', cmake)
        for check in (
            "OTAFLEET_START_HOOK EQUAL -1",
            "OTAFLEET_HEALTH_HOOK EQUAL -1",
            "OTAFLEET_HEALTH_AVAILABILITY_HOOK EQUAL -1",
        ):
            self.assertIn(check, cmake)
        runtime = (
            ROOT / "apps" / "device_runtime" / "src" / "profile"
            / "profile_runtime.c"
        ).read_text(encoding="utf-8")
        self.assertIn("#if !defined(OTAFLEET_EXTERNAL_APPLICATION)", runtime)

    def test_no_cross_board_source_links(self):
        ota = ROOT / "apps" / "ota"
        nested_board_dirs = {
            path.name for path in ota.rglob("*")
            if path.is_dir() and path.name in BOARD_NAMES
        }
        self.assertEqual(set(), nested_board_dirs)

        for path in source_paths(ROOT):
            if any(part in {".git", "build", "node_modules"} for part in path.parts):
                continue
            self.assertFalse(path.is_symlink(), str(path))

    def test_header_guards_are_board_namespaced_and_unique(self):
        guards = {}
        for header in (ROOT / "apps").rglob("*.h"):
            relative = header.relative_to(ROOT)
            if any(part in IGNORED_TREES or part == "tests" for part in relative.parts):
                continue
            text = header.read_text(encoding="utf-8", errors="ignore")
            match = re.search(r"^#ifndef ([A-Z][A-Z0-9_]*)$", text, re.MULTILINE)
            if text.startswith("#pragma once") or "\n#pragma once\n" in text:
                self.assertTrue("include" in header.parts, str(relative))
                continue
            self.assertIsNotNone(match, str(relative))
            guard = match.group(1)
            self.assertTrue(
                guard.startswith((f"OTAFLEET_{PREDECESSOR.upper()}_", "DMIS31_")), guard
            )
            self.assertIn(f"#define {guard}\n", text, str(header))
            self.assertNotIn(guard, guards, f"{guard}: {header} / {guards.get(guard)}")
            guards[guard] = header

    def test_runtime_uses_dmi_and_legacy_otafleet_namespaces(self):
        legacy = []
        preprocessor = re.compile(
            r"^\s*#\s*(?:define|ifdef|ifndef|if\s+defined\s*\()\s*"
            r"(?:CONFIG_)?EDGEFLEET_[A-Z0-9_]+",
            re.MULTILINE,
        )
        callable_identifier = re.compile(r"\bedgefleet_[A-Za-z0-9_]+\s*\(")
        kconfig_identifier = re.compile(
            r"\b(?:CONFIG_)?EDGEFLEET_[A-Z0-9_]+"
        )

        for source_root in (ROOT / "apps", ROOT / "scripts", ROOT / "config"):
            if not source_root.exists():
                continue
            for path in source_paths(source_root):
                if not path.is_file() or any(
                    part in {"build", "node_modules", "dist", "__pycache__"}
                    for part in path.parts
                ):
                    continue
                if (
                    path.suffix not in {".c", ".cpp", ".h", ".conf"}
                    and path.name != "Kconfig"
                ):
                    continue
                text = path.read_text(encoding="utf-8", errors="ignore")
                patterns = (preprocessor, callable_identifier)
                if path.suffix == ".conf" or path.name == "Kconfig":
                    patterns += (kconfig_identifier,)
                if any(pattern.search(text) for pattern in patterns):
                    legacy.append(str(path.relative_to(ROOT)))

        self.assertEqual([], legacy)
        cmake = (ROOT / "apps/device_runtime/config/companion.cmake").read_text()
        self.assertIn("DMI_OPUS_ENABLED", cmake)
        self.assertNotIn("OTAFLEET_", cmake)
        self.assertNotIn("esp32s3_devkitc", cmake)


if __name__ == "__main__":
    unittest.main()
