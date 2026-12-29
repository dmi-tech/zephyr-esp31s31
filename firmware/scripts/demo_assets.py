"""Pack the existing LCD layers used in the offline ST7796S exercise."""
import lzma
from pathlib import Path
import re
import struct
import sys


INTERACTION = Path(__file__).resolve().parents[1] / "apps/device_runtime/include/face/lcd/interaction.g.h"
STATES = ("IDLE", "HAPPY", "THINKING", "CURIOUS", "CONFUSED", "SLEEPING")


def compact(source, interaction=INTERACTION):
    definitions = {}
    for key, value in re.findall(
        r"^#define IX_(\w+) (\d+)$", interaction.read_text(), re.MULTILINE
    ):
        if key in definitions:
            raise ValueError("duplicate interaction definition")
        definitions[key] = int(value)
    if "COUNT" not in definitions or any("STATE_" + key not in definitions for key in STATES):
        raise ValueError("incomplete demo mapping")
    count_states = definitions["COUNT"]
    selected = {definitions["STATE_" + state] for state in STATES}
    if len(selected) != len(STATES) or min(selected) < 1 or max(selected) > count_states:
        raise ValueError("invalid demo state mapping")
    prefix, tables = source.split("static const uint32_t eyes", 1)
    tables, raw = tables.split("static const uint8_t atlas[]={", 1)
    data = bytes(map(int, re.findall(r"\d+", raw)))
    offsets = sorted({int(x) for row in re.findall(r"\{([\d,]+)\}", tables)
                      for x in row.split(",") if x})
    if not offsets or offsets[0] != 0 or offsets[-1] >= len(data):
        raise ValueError("invalid atlas offsets")
    ends = dict(zip(offsets, offsets[1:] + [len(data)]))
    packed, positions = bytearray(), {}

    def relocate(offset):
        if offset not in positions:
            positions[offset] = len(packed)
            packed.extend(data[offset:ends[offset]])
        return str(positions[offset])

    out = [prefix]
    for name, count, width in (("eyes", count_states, 10), ("mouth", count_states, 8), ("speech", 6, 13)):
        block = tables.split("};", 1)
        tables = block[1]
        rows = [list(map(int, row.strip(",").split(",")))
                for row in re.findall(r"\{([\d,]+)\}", block[0])]
        if len(rows) != count or any(len(row) != width for row in rows):
            raise ValueError("unexpected LCD table " + name)
        out.append(f"static const uint32_t {name}[][{width}]={{")
        for i, row in enumerate(rows):
            # Preserve the protocol IDs. Only local demo states are selected.
            if name != "speech" and i + 1 not in selected:
                row = rows[definitions["STATE_IDLE"] - 1]
            out.append("{" + ",".join(map(relocate, row)) + "},")
        out.append("};")
    out.append("static const uint8_t atlas[]={")
    for i in range(0, len(packed), 64):
        out.append(",".join(map(str, packed[i:i + 64])) + ",")
    return "\n".join(out) + "\n};\n"


def greeting(pcm):
    if not pcm:
        return "/* No local greeting. Use a short speaker test tone. */\n"
    if not 320 <= len(pcm) <= 64000 or len(pcm) % 2 or pcm.startswith(b"RIFF"):
        raise ValueError("expected 10–2000 ms of raw 16 kHz mono signed PCM16LE")
    samples = struct.unpack(f"<{len(pcm) // 2}h", pcm)
    return "#define DEMO_VOICE 1\nstatic const int16_t greeting[] = {\n" + "\n".join(
        ",".join(map(str, samples[i:i + 24])) + "," for i in range(0, len(samples), 24)
    ) + "\n};\n"


if __name__ == "__main__":
    atlas, directory, voice = sys.argv[1:]
    dest = Path(directory)
    with lzma.open(atlas, "rt") as stream:
        (dest / "lcd_atlas.h").write_text(compact(stream.read()))
    (dest / "demo_pcm.h").write_text(greeting(Path(voice).read_bytes() if voice else None))
