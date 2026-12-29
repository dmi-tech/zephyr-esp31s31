# SPDX-License-Identifier: Apache-2.0
"""Compile the LCD layout for both Zephyr and the LVGL memory display."""

import json
import re
import sys
from pathlib import Path

BOUNDS = {
    "caption_gutter": (0, 80),
    "compact_gutter": (0, 24),
    "caption_bottom": (0, 18),
    "compact_bottom": (0, 4),
    "content_height": (260, 320),
    "compact_trim": (0, 14),
    "compact_height": (80, 240),
    "face_gap": (0, 12),
    "compact_gap": (0, 5),
    "default_scale": (0, 2),
    "audio_hold_ms": (40, 250),
    "refresh_ms": (10, 33),
}


def unique(pairs):
    obj = {}
    for name, value in pairs:
        if name in obj:
            raise ValueError(f"Duplicate LCD setting: {name}")
        obj[name] = value
    return obj


def render(raw):
    data = json.loads(raw, object_pairs_hook=unique)
    fields = BOUNDS.keys() | {"ink"}
    if not isinstance(data, dict) or data.keys() != fields:
        diff = sorted(fields ^ data.keys()) if isinstance(data, dict) else ["root"]
        raise ValueError(f"Invalid LCD keys: {diff}")
    ink = data["ink"]
    if not isinstance(ink, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", ink):
        raise ValueError("Invalid LCD ink")
    rgb = bytes.fromhex(ink[1:])
    if sum(c * w for c, w in zip(rgb, (3, 6, 1))) < 1600:
        raise ValueError("LCD ink is too dark for the black panel")
    header = ["#pragma once", f"#define LCD_INK 0x{ink[1:]}"]
    for key, (low, high) in BOUNDS.items():
        if type(data[key]) is not int or not low <= data[key] <= high:
            raise ValueError(f"Invalid LCD setting: {key}")
        header.append(f"#define LCD_{key.upper()} {data[key]}")
    return "\n".join(header) + "\n"


if __name__ == "__main__":
    src, output = map(Path, sys.argv[1:])
    output.write_text(render(src.read_bytes()))
