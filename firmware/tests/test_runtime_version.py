"""Check release identity across Zephyr header generation and MCUboot headers."""
import importlib.util
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('release_version', ROOT / 'scripts/verify_runtime_version.py')
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class RuntimeVersionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.build = Path(self.temp.name)
        self.folder = self.build / 'device_runtime/zephyr'
        self.header = self.folder / 'include/generated/zephyr/app_version.h'
        self.header.parent.mkdir(parents=True)
        self.header.write_text('#define APP_VERSION_STRING "1.0.0"\n#include<zephyr/otafleet_release_version.h>\n')
        self.custom = self.header.with_name('otafleet_release_version.h')
        self.custom.write_text('#undef APP_VERSION_STRING\n#define APP_VERSION_STRING "1.2.3"\n'
                               '#define APP_VERSION_MAJOR 1\n#define APP_VERSION_MINOR 2\n#define APP_PATCHLEVEL 3\n')
        data = bytearray(32)
        struct.pack_into('<I', data, 0, 0x96f3b83d)
        struct.pack_into('<BBHI', data, 20, 1, 2, 3, 0)
        self.image = self.folder / 'zephyr.signed.bin'
        self.image.write_bytes(data)

    def test_effective_custom_version_matches_signed_release(self):
        release.verify(self.build, '1.2.3')
        with self.assertRaises(ValueError):
            release.verify(self.build, '1.0.0')

    def test_dialogue_version_overrides_default_and_must_exist(self):
        self.header.write_text(self.header.read_text().replace('otafleet_release_', 'dialogue_'))
        with self.assertRaisesRegex(ValueError, 'missing'):
            release.verify(self.build, '1.2.3')
        self.custom.rename(self.header.with_name('dialogue_version.h'))
        release.verify(self.build, '1.2.3')
        with self.assertRaises(ValueError):
            release.verify(self.build, '1.0.0')

    def test_signed_version_tampering_is_rejected(self):
        for offset in (0, 20, 22, 24):
            original = self.image.read_bytes()
            changed = bytearray(original)
            changed[offset] ^= 1
            self.image.write_bytes(changed)
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                release.verify(self.build, '1.2.3')
            self.image.write_bytes(original)

    def test_numeric_mismatch_missing_or_symlink_custom_header_is_rejected(self):
        original = self.custom.read_text()
        self.custom.write_text(original.replace('APP_PATCHLEVEL 3', 'APP_PATCHLEVEL 4'))
        with self.assertRaises(ValueError):
            release.verify(self.build, '1.2.3')
        self.custom.unlink()
        with self.assertRaises(ValueError):
            release.verify(self.build, '1.2.3')
        other = self.custom.with_suffix('.source')
        other.write_text(original)
        self.custom.symlink_to(other)
        with self.assertRaises(ValueError):
            release.verify(self.build, '1.2.3')

    @unittest.skipUnless(shutil.which('cmake') and shutil.which('ninja'), 'needs CMake/Ninja')
    def test_pinned_zephyr_command_emits_valid_customization(self):
        zephyr = ROOT.parent / 'zephyr'
        if not (zephyr / 'cmake/gen_version_h.cmake').is_file():
            self.skipTest('pinned Zephyr workspace is not installed')
        source = self.build / 'cmake-source'
        source.mkdir()
        # Reproduce the pinned upstream command, including its quoting behavior.
        source.joinpath('CMakeLists.txt').write_text(
            'cmake_minimum_required(VERSION 3.20)\nproject(header_test NONE)\n'
            'add_custom_target(app_version_h ALL COMMAND ${CMAKE_COMMAND}'
            f' -DZEPHYR_BASE={zephyr} -DVERSION_TYPE=APP'
            f' -DVERSION_FILE={ROOT / "apps/device_runtime/VERSION"}'
            ' -DAPP_VERSION_CUSTOMIZATION=\"$<TARGET_PROPERTY:app_version_h,APP_VERSION_CUSTOMIZATION>\"'
            f' -DOUT_FILE={self.header} -P {zephyr}/cmake/gen_version_h.cmake)\n'
            'set_property(TARGET app_version_h PROPERTY APP_VERSION_CUSTOMIZATION '
            '"#include<zephyr/otafleet_release_version.h>")\n')
        subprocess.run(['cmake', '-S', str(source), '-B', str(source / 'build'), '-G', 'Ninja'],
                       capture_output=True, check=True, timeout=30)
        subprocess.run(['cmake', '--build', str(source / 'build')], capture_output=True, check=True, timeout=30)
        self.assertIn('#include<zephyr/otafleet_release_version.h>', self.header.read_text())
        release.verify(self.build, '1.2.3')


if __name__ == '__main__':
    unittest.main()
