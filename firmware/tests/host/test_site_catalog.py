#!/usr/bin/env python3
"""Public/private endpoint catalog contract."""

import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "site_catalog.py"
CATALOG = ROOT / "config" / "site-catalog.json"
SPEC = importlib.util.spec_from_file_location("site_catalog", SCRIPT)
SITE_CATALOG = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SITE_CATALOG)


class SiteCatalogTests(unittest.TestCase):
    def test_reviewed_endpoints_and_default(self):
        document = SITE_CATALOG.load_catalog(CATALOG)
        self.assertEqual("fw.dmi.io.vn", SITE_CATALOG.resolve(document))
        self.assertEqual("fw.dmi.com.vn", SITE_CATALOG.resolve(document, "private"))
        self.assertEqual(
            "fw.dmi.io.vn",
            SITE_CATALOG.resolve(document, field="control_relay_host"),
        )
        self.assertEqual(
            "",
            SITE_CATALOG.resolve(document, "private", "control_relay_host"),
        )
        self.assertEqual(
            "ota-gateway.dmi.com.vn",
            SITE_CATALOG.resolve(document, field="control_host"),
        )
        self.assertEqual(
            "time.cloudflare.com",
            SITE_CATALOG.resolve(document, field="time_host"),
        )

    def test_catalog_contains_no_board_or_soc_routing(self):
        serialized = CATALOG.read_text().lower()
        for token in ("esp32", "stm32", "mcxn", "pse", "imx", "genio", "soc", "board"):
            self.assertNotIn(token, serialized)

    def test_unknown_site_fails_closed(self):
        result = subprocess.run(
            ["python3", str(SCRIPT), "--site", "missing"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(2, result.returncode)
        self.assertEqual("", result.stdout)

    def test_invalid_hostname_is_rejected(self):
        invalid = {
            "schema_version": 3,
            "default_site": "public",
            "console_host": "ota.dmi.io.vn",
            "sites": {"public": {
                "artifact_host": "https://fw.invalid/path",
                "control_host": "ota-gateway.dmi.com.vn",
                "control_relay_host": "fw.dmi.io.vn",
                "time_host": "time.cloudflare.com",
            }},
        }
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sites.json"
            path.write_text(json.dumps(invalid))
            with self.assertRaises(ValueError):
                SITE_CATALOG.load_catalog(path)

    def test_console_host_cannot_be_selected_as_device_endpoint(self):
        invalid = {
            "schema_version": 3,
            "default_site": "public",
            "console_host": "ota.dmi.io.vn",
            "sites": {"public": {
                "artifact_host": "fw.dmi.io.vn",
                "control_host": "ota-gateway.dmi.com.vn",
                "control_relay_host": "ota.dmi.io.vn",
                "time_host": "time.cloudflare.com",
            }},
        }
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sites.json"
            path.write_text(json.dumps(invalid))
            with self.assertRaises(ValueError):
                SITE_CATALOG.load_catalog(path)


if __name__ == "__main__":
    unittest.main()
