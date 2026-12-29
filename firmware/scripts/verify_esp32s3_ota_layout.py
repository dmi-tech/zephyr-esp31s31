#!/usr/bin/env python3
"""Fail closed when the ESP32-S3 app and MCUboot use different flash maps."""

from __future__ import annotations

import argparse
import re
from pathlib import Path


EXPECTED_PARTITIONS = {
    "boot_partition": (0x000000, 0x010000),
    "sys_partition": (0x010000, 0x010000),
    "slot0_partition": (0x020000, 0x4C0000),
    "slot1_partition": (0x4E0000, 0x4C0000),
    "recovery_partition": (0x9A0000, 0x4C0000),
    "storage_partition": (0xE60000, 0x17D000),
    "boot_health_a_partition": (0xFDD000, 0x001000),
    "boot_health_b_partition": (0xFDE000, 0x001000),
    "marker_partition": (0xFDF000, 0x001000),
    "scratch_partition": (0xFE0000, 0x01F000),
}
EXPECTED_FLASH = (0x000000, 0x1000000)


def parse_cells(text: str, label: str, node_name: str) -> tuple[int, int]:
    match = re.search(
        rf"\b{re.escape(label)}:\s+{re.escape(node_name)}[^\s{{]*\s*\{{"
        rf"(?P<body>.*?)\n\s*\}};",
        text,
        flags=re.DOTALL,
    )
    if not match:
        raise ValueError(f"missing devicetree node label: {label}")
    reg = re.search(r"\breg\s*=\s*<\s*([^>]+)>", match.group("body"))
    if not reg:
        raise ValueError(f"missing reg cells for devicetree node: {label}")
    cells = [int(token, 0) for token in reg.group(1).split()]
    if len(cells) != 2:
        raise ValueError(f"expected two reg cells for {label}, got {cells}")
    return cells[0], cells[1]


def read_layout(dts_path: Path) -> dict[str, tuple[int, int]]:
    text = dts_path.read_text(encoding="utf-8")
    layout = {"flash0": parse_cells(text, "flash0", "flash@")}
    layout.update(
        {
            label: parse_cells(text, label, "partition@")
            for label in EXPECTED_PARTITIONS
        }
    )
    return layout


def verify_mcumgr_console_isolation(dts_path: Path, config_path: Path) -> None:
    if "CONFIG_UART_MCUMGR=y" not in config_path.read_text(encoding="utf-8").splitlines():
        return
    dts = dts_path.read_text(encoding="utf-8")
    chosen = {}
    for name in ("zephyr,console", "zephyr,uart-mcumgr"):
        match = re.search(rf"^\s*{re.escape(name)}\s*=\s*&([\w]+);", dts, re.MULTILINE)
        if match is None:
            raise ValueError(f"missing active {name} binding")
        chosen[name] = match.group(1)
    if chosen["zephyr,console"] == chosen["zephyr,uart-mcumgr"]:
        raise ValueError("USB MCUmgr and UART console must use separate devices")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True, type=Path)
    args = parser.parse_args()

    dts_files = {
        "application": args.build_dir / "device_runtime/zephyr/zephyr.dts",
        "mcuboot": args.build_dir / "mcuboot/zephyr/zephyr.dts",
    }
    missing = [str(path) for path in dts_files.values() if not path.is_file()]
    if missing:
        parser.error("missing generated devicetree: " + ", ".join(missing))

    layouts = {name: read_layout(path) for name, path in dts_files.items()}
    expected = {"flash0": EXPECTED_FLASH, **EXPECTED_PARTITIONS}
    for image_name, layout in layouts.items():
        if layout != expected:
            raise SystemExit(
                f"[ERR] {image_name} ESP32-S3 OTA layout is unsafe: "
                f"expected={expected!r} actual={layout!r}"
            )
    if layouts["application"] != layouts["mcuboot"]:
        raise SystemExit("[ERR] ESP32-S3 application and MCUboot flash maps differ")

    verify_mcumgr_console_isolation(
        dts_files["application"],
        args.build_dir / "device_runtime/zephyr/.config",
    )

    print("[OK] ESP32-S3 A/B/recovery layout and USB MCUmgr console isolation")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
