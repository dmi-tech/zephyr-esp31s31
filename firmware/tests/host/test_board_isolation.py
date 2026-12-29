"""Negative fixtures for content and resolved-input board isolation."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("isolation", ROOT / "scripts/check_board_isolation.py")
ISOLATION = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ISOLATION)


class BoardIsolationTests(unittest.TestCase):
    def test_owned_sources(self):
        result = ISOLATION.audit(ROOT)
        self.assertGreater(result["sources_scanned"], 0)
        self.assertEqual([], result["findings"])

    def test_hidden_implementation_and_private_include(self):
        for text in ('void imx93_private_backend(void) {}', '#include "stm32_private.h"'):
            with self.subTest(text=text), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                (root / 'apps').mkdir()
                (root / 'apps/common.c').write_text(text)
                self.assertTrue(ISOLATION.audit(root)["findings"])

    def test_escaping_cmake_import(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'apps').mkdir()
            (root / 'apps/CMakeLists.txt').write_text('target_sources(app PRIVATE ../../other-board/source.c)')
            self.assertTrue(ISOLATION.audit(root)["findings"])

    def test_external_compile_input_and_include(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / 'firmware'
            (root / 'apps').mkdir(parents=True)
            source = root / 'apps/common.c'
            source.write_text('int value;')
            database = root / 'compile_commands.json'
            for source_file, include in [(str(source), '/outside/include'), ('/outside/source.c', str(root))]:
                database.write_text(json.dumps([{'directory': str(root), 'file': source_file,
                    'arguments': ['cc', '-I', include, '-c', source_file]}]))
                self.assertTrue(ISOLATION.audit(root, [database])["findings"])

    def test_forced_header_and_system_include_escape(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / 'firmware'
            (root / 'apps').mkdir(parents=True)
            source = root / 'apps/common.c'
            source.write_text('int value;')
            database = root / 'compile_commands.json'
            for flag in ('-isystem', '-iquote', '-include', '-imacros'):
                database.write_text(json.dumps([{'directory': str(root), 'file': str(source),
                    'arguments': ['cc', flag, '/outside/input', '-c', str(source)]}]))
                self.assertTrue(ISOLATION.audit(root, [database])["findings"])

    def test_symlink_and_empty_scan(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertTrue(ISOLATION.audit(root)["findings"])
            (root / 'apps').mkdir()
            (root / 'apps/common.c').symlink_to('/outside/source.c')
            self.assertTrue(ISOLATION.audit(root)["findings"])


if __name__ == '__main__':
    unittest.main()
