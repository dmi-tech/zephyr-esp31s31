#!/usr/bin/env python3
"""The factory flow must choose the DMIS31-owned pinned toolchain."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class ToolchainPathContractTests(unittest.TestCase):
    def test_build_selects_private_toolchain_and_prevents_legacy_flash(self):
        text = (ROOT / "scripts/build_target.sh").read_text()
        self.assertIn("cd ../.venv/bin", text)
        self.assertIn("ZEPHYR_SDK_INSTALL_DIR", text)
        self.assertIn("bash scripts/check_environment.sh", text)
        for name in ("provision.sh", "flash_esp32s3_sysbuild.sh", "package_esp32s3_ota.sh"):
            script = (ROOT / "scripts" / name).read_text().splitlines()
            self.assertEqual(script[2], "exit 2")

    def test_environment_binds_ninja_distribution_and_binary_version(self):
        text = (ROOT / "scripts/check_environment.sh").read_text()
        self.assertIn('version("ninja")', text)
        self.assertIn("NINJA_PACKAGE_VERSION", text)
        self.assertIn('ninja --version', text)
        self.assertIn('riscv64-zephyr-elf-gcc', text)

    def test_environment_resolves_west_from_its_own_board_directory(self):
        text = (ROOT / "scripts" / "check_environment.sh").read_text(encoding="utf-8")

        self.assertIn('cd "${PROJECT_DIR}"', text)


if __name__ == "__main__":
    unittest.main()
