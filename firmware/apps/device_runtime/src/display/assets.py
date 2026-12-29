"""Generate original full-screen frames. No external artwork or fonts required."""
from itertools import groupby
from pathlib import Path
from struct import pack
import sys

from PIL import Image, ImageDraw

NAMES = "idle happy sad excited surprise thinking listen speaking sleeping confused love laughing cheer party connect offline".split()
INK = "#172748"
CREAM = "#fff5dc"
PINK = "#ff7786"


def frame(character, mood, step):
    mam = character == "MAM"
    accent = "#55e6ad" if mam else "#ffbc51"
    img = Image.new("RGB", (480, 320), "#102449" if mam else "#372554")
    d = ImageDraw.Draw(img)
    for x, y in [(33, 58), (446, 235), (36, 243), (421, 32)]:
        r = 4 + (step + x) % 6
        d.polygon([(x, y-r), (x+3, y-2), (x+r, y), (x+2, y+2),
                   (x, y+r), (x-2, y+2), (x-r, y), (x-3, y-2)], accent)
    d.rounded_rectangle((28, 115, 452, 207), 34, accent)
    d.rounded_rectangle((54, 42, 426, 275), 96, accent)
    d.rounded_rectangle((64, 52, 416, 265), 86, CREAM)
    if mam:
        d.ellipse((186, 8, 242, 43), accent)
        d.ellipse((237, 3, 288, 42), "#baff72")
    else:
        d.line((240, 43, 240, 22), accent, 8)
        d.ellipse((224, 2, 256, 34), PINK)
    dx = (0, -12, -12, 0, 12, 0)[step]
    dy = -12 if mood == "thinking" else 0
    for x in (156, 324):
        d.ellipse((x-31, 181, x+31, 200), "#ffb6a5")
        if step == 3 or mood == "sleeping":
            d.arc((x-35, 118, x+35, 154), 10, 170, INK, 9)
        elif mood == "love":
            d.ellipse((x-37, 104, x+2, 144), PINK)
            d.ellipse((x-2, 104, x+37, 144), PINK)
            d.polygon([(x-35, 133), (x+35, 133), (x, 170)], PINK)
        else:
            radius = 37 if mood in ("excited", "surprise", "party") else 29
            cx, cy = x + dx, 138 + dy
            d.ellipse((cx-radius, cy-radius, cx+radius, cy+radius), INK)
            d.ellipse((cx-15, cy-18, cx, cy-3), "white")
        slope = -10 if mood in ("sad", "offline") else 0
        if mood == "confused" and x == 324:
            slope = -15
        if slope:
            d.line((x-22, 87, x+22, 87 + (slope if x == 156 else -slope)), INK, 6)
        else:
            d.arc((x-22, 78, x+22, 101), 195, 345, INK, 5)
    gap = (0, 7, 19, 4, 14, 3)[step]
    if mood in ("sad", "offline", "confused"):
        d.arc((208, 207-gap//2, 272, 253), 190, 350, INK, 8)
    elif mood in ("surprise", "speaking", "laughing", "excited"):
        d.ellipse((211, 196-gap//2, 269, 218+gap), INK)
        d.ellipse((224, 207+gap, 256, 215+gap), PINK)
    else:
        w = 48 if mood in ("happy", "cheer", "party") else 30
        d.arc((240-w, 175, 240+w, 220+gap), 5, 175, INK, 9)
    if mood in ("thinking", "listen", "connect", "sleeping"):
        for i in range(3):
            x = 363 + 24*i
            y = 55 - 7*i
            d.ellipse((x, y, x+17, y+17), PINK if i == step % 3 else "white")
    if mood in ("sad", "cheer", "party", "laughing", "offline"):
        color = "#58aaff" if mood == "sad" else PINK
        for x in (99, 376):
            y = 168 + step*6
            d.ellipse((x-6, y, x+6, y+16), color)
    if mood == "listen":
        for r in (18, 30, 42):
            d.arc((422-r, 159-r, 422+r, 159+r), -55, 55, INK, 6)
    elif mood == "connect":
        d.line((345, 47, 374, 21, 403, 47), PINK, 6)
    elif mood == "party":
        d.polygon([(195, 45), (247, 0), (285, 45)], PINK)
    elif mood == "offline":
        d.line((211, 45, 269, 12), INK, 8)
    elif mood == "excited":
        d.ellipse((230, 65, 250, 85), PINK)
    elif mood == "speaking":
        d.arc((264, 181, 305, 230), -55, 55, PINK, 6)
    return img


# Lip-sync (plan stage 4): the mouth box of every face (face.h MOUTH_*). It holds
# the mouth of all 16 moods and 6 frames and nothing else (cream, ink, pink),
# so a mouth picture pasted there replaces the clip's mouth whole.
MOUTH_BOX = (188, 172, 104, 88)  # x, y, width, height
MOUTHS = 4  # audio_mgr.h: 0 closed .. 3 wide


def mouth(level):
    """Mouth picture for one loudness level, the size of MOUTH_BOX."""
    x0, y0, w, h = MOUTH_BOX
    img = Image.new("RGB", (480, 320), CREAM)
    d = ImageDraw.Draw(img)
    if level == 0:  # closed: the idle smile
        d.arc((210, 175, 270, 220), 5, 175, INK, 9)
    else:
        half_w = (17, 24, 31)[level - 1]
        top, bottom = ((199, 217), (193, 227), (186, 238))[level - 1]
        d.ellipse((240 - half_w, top, 240 + half_w, bottom), INK)
        tongue = (bottom - top) // 3
        d.ellipse((240 - half_w // 2, bottom - tongue - 3, 240 + half_w // 2, bottom - 3), PINK)
    return img.crop((x0, y0, x0 + w, y0 + h))


def encode(img):
    data = bytearray()
    pixels_rgb = img.get_flattened_data() if hasattr(img, "get_flattened_data") else img.getdata()
    for (r, g, b), pixels in groupby(pixels_rgb):
        count = sum(1 for _ in pixels)
        color = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
        while count:
            n = min(count, 65535)
            data.extend(pack("<HH", n, color))
            count -= n
    return data


def generate(out):
    for character in ("MIT", "MAM"):
        folder = out / "sd" / "ROBOT" / "DISPLAY" / character
        folder.mkdir(parents=True, exist_ok=True)
        for index, mood in enumerate(NAMES):
            data = b"".join(encode(frame(character, mood, i)) for i in range(6))
            (folder / f"{index:02}.BIN").write_bytes(data)
            if character == "MIT" and not index:
                (out / "idle.inc").write_text(",".join(map(str, data)) + "\n")
    mouths = b"".join(encode(mouth(level)) for level in range(MOUTHS))
    (out / "mouth.inc").write_text(",".join(map(str, mouths)) + "\n")


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
