#!/usr/bin/env python3
"""Compile display tokens, operator labels and local diagnostic timing."""

import json
import re
import sys
from pathlib import Path

from robot_lcd import render as lcd_style
from robot_lcd import unique

BOUNDS = {
    "timing": {
        "sample_ms": (100, 5000),
        "report_ms": (1000, 60000),
        "ip_timeout_ms": (5000, 120000),
    },
    "display": {
        "gutter": (12, 32),
        "brightness_pct": (10, 100),
        "header_y": (8, 20),
        "row_y": (52, 72),
        "row_step": (32, 43),
        "footer_y": (270, 290),
    },
}
COLORS = ["background", "title", "accent", "text", "note", "ok", "wait", "error"]
LABELS = [
    "title",
    "scope",
    "profile",
    "clock",
    "ca",
    "carrier",
    "address",
    "static",
    "dhcp",
]
STATES = [
    "UNCHECKED",
    "OK",
    "ABSENT",
    "READ_ERROR",
    "BAD_FORMAT",
    "BAD_CRC",
    "NO_TIME",
    "NEED_TIME",
    "NOT_CA",
    "NOT_YET_VALID",
    "EXPIRED",
    "NO_LINK",
    "BAD_ADDRESS",
    "ACD_FAILED",
    "CONFLICT",
    "PROBING",
    "WAIT_DHCP",
    "TIMEOUT_IP",
    "CHECK_CRYPTO",
]


def validate_keys(obj, keys, group):
    if not isinstance(obj, dict) or obj.keys() != set(keys):
        raise ValueError(f"Invalid diagnostics keys for {group}")


def render(raw):
    data = json.loads(raw, object_pairs_hook=unique)
    validate_keys(data, [*BOUNDS, "colors", "labels", "states"], "profile")
    lines = ["#pragma once"]
    for group, fields in BOUNDS.items():
        validate_keys(data[group], fields, group)
        for name, (low, high) in fields.items():
            value = data[group][name]
            if type(value) is not int or not low <= value <= high:
                raise ValueError(f"Invalid diagnostics {name}")
            lines.append(f"#define DIAG_{name.upper()} {value}")
    timing = data["timing"]
    if timing["sample_ms"] > min(timing["report_ms"], timing["ip_timeout_ms"]):
        raise ValueError("Invalid diagnostics sample_ms")
    validate_keys(data["colors"], COLORS, "colors")
    for name, value in data["colors"].items():
        if not isinstance(value, str) or not re.fullmatch(r"#[0-9A-Fa-f]{6}", value):
            raise ValueError(f"Invalid diagnostics color {name}")
        lines.append(f"#define DIAG_COLOR_{name.upper()} 0x{value[1:]}")
    for group, fields in (("states", STATES), ("labels", LABELS)):
        validate_keys(data[group], fields, group)
        for name, text in data[group].items():
            # The panel's two Montserrat subsets cover printable ASCII.
            limit = 21 if name in ("title", "scope") else 14
            if (
                not isinstance(text, str)
                or not text.strip()
                or len(text) > limit
                or not re.fullmatch(r"[a-zA-Z0-9 /()_.+-]+", text)
            ):
                raise ValueError(f"Invalid diagnostics text {name}")
            lines.append(f'#define DIAG_{group.upper()}_{name.upper()} "{text}"')
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    cfg, lcd, output = map(Path, sys.argv[1:])
    output.write_text(lcd_style(lcd.read_bytes()) + render(cfg.read_bytes()))
