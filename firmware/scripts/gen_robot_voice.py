#!/usr/bin/env python3
"""Build a VPK1 pack from authorized 16-bit WAV recordings for the offline deck."""
import argparse
import math
from pathlib import Path
import re
import struct
import wave

from robot_loud import louder

DECK = Path(__file__).resolve().parents[1] / "apps/device_runtime/assets/lessons/themes.txt"
RATE = 16000

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
        60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337,
        371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
        1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
        22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


class Adpcm:
    """IMA ADPCM, same arithmetic as src/audio/audio.c."""

    def __init__(self, pred=0, index=0):
        self.pred, self.index = pred, index

    def _step(self, code):
        step = STEP[self.index]
        diff = step >> 3
        if code & 4:
            diff += step
        if code & 2:
            diff += step >> 1
        if code & 1:
            diff += step >> 2
        p = self.pred - diff if code & 8 else self.pred + diff
        self.pred = max(-32768, min(32767, p))
        self.index = max(0, min(88, self.index + INDEX[code & 15]))
        return self.pred

    def _code(self, s):
        step = STEP[self.index]
        diff, code = s - self.pred, 0
        if diff < 0:
            code, diff = 8, -diff
        if diff >= step:
            code |= 4
            diff -= step
        if diff >= step >> 1:
            code |= 2
            diff -= step >> 1
        if diff >= step >> 2:
            code |= 1
        self._step(code)
        return code

    def encode(self, pcm):
        if len(pcm) % 2:
            pcm = list(pcm) + [0]
        out = bytearray()
        for i in range(0, len(pcm), 2):
            out.append(self._code(pcm[i]) | self._code(pcm[i + 1]) << 4)
        return bytes(out)

    def decode(self, data):
        out = []
        for b in data:
            out.append(self._step(b & 15))
            out.append(self._step(b >> 4))
        return out


def read_wav(path):
    with wave.open(path) as w:
        if w.getsampwidth() != 2:
            raise SystemExit("%s: need 16-bit PCM" % path)
        ch, rate = w.getnchannels(), w.getframerate()
        raw = w.readframes(w.getnframes())
    pcm = list(struct.unpack("<%dh" % (len(raw) // 2), raw))
    if ch > 1:
        pcm = [sum(pcm[i:i + ch]) // ch for i in range(0, len(pcm), ch)]
    if rate != RATE:  # linear resampling is enough for speech at 16 kHz
        n = int(len(pcm) * RATE / rate)
        res = []
        for i in range(n):
            x = i * rate / RATE
            k = int(x)
            f = x - k
            a = pcm[k]
            b = pcm[k + 1] if k + 1 < len(pcm) else a
            res.append(int(a + (b - a) * f))
        pcm = res
    return pcm


def condition(pcm):
    """Trim silence, compress to about -11 dBFS (robot_loud.py), fade 5 ms."""
    thr = 32768 * 10 ** (-45 / 20)
    idx = [i for i, s in enumerate(pcm) if abs(s) > thr]
    if not idx:
        return []
    pad = RATE // 100
    pcm = pcm[max(0, idx[0] - pad):idx[-1] + pad]
    pcm = [int(s) for s in louder(pcm)]
    f = RATE // 200
    for i in range(min(f, len(pcm))):
        pcm[i] = pcm[i] * i // f
        pcm[-1 - i] = pcm[-1 - i] * i // f
    return pcm


def _fresh(pred, index):
    a = Adpcm()
    a.pred, a.index = pred, index
    return a


def write_pack(clips, path):
    clips = sorted(clips.items())
    n = len(clips)
    index, data = bytearray(), bytearray()
    base = 16 + 24 * n
    for word, pcm in clips:
        if len(pcm) % 2:
            pcm = pcm + [0]
        # start at the first sample with the step size that fits the start best
        pred, best = int(pcm[0]), None
        for k in range(0, 89, 8):
            enc = Adpcm()
            enc.pred, enc.index = pred, k
            got = enc.decode(_fresh(pred, k).encode(pcm[:320]))
            err = sum((a - b) ** 2 for a, b in zip(got, pcm[:320]))
            if best is None or err < best[0]:
                best = (err, k)
        body = _fresh(pred, best[1]).encode(pcm)
        index += word.encode().ljust(16, b"\0")[:16]
        index += struct.pack("<II", base + len(data), len(pcm))
        data += struct.pack("<hBB", pred, best[1], 0) + body
    with open(path, "xb") as f:
        f.write(b"VPK1" + struct.pack("<III", n, RATE, 16))
        f.write(index)
        f.write(data)
    total = sum(len(p) for _, p in clips)
    print("[OK] %s: %d words, %.1f s of speech, %.2f MB" % (
        path, n, total / RATE, path.stat().st_size / 1e6))



def words():
    result = []
    for line in DECK.read_text().splitlines():
        row = line.partition("#")[0].split()
        if row:
            if len(row) != 2 or not re.fullmatch("[a-z0-9']{1,15}", row[1]) or row[1] in result:
                raise ValueError("Unsupported or duplicate lesson word")
            result.append(row[1])
    if not result:
        raise ValueError("Empty lesson deck")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("words")
    pack = actions.add_parser("pack")
    pack.add_argument("wavdir", type=Path)
    pack.add_argument("--ready", action="store_true", help="keep existing levels")
    pack.add_argument("-o", type=Path, required=True)
    args = parser.parse_args()
    if args.action == "words":
        print(*words(), sep="\n")
        return
    clips = {}
    for word in words():
        path = args.wavdir / (word + ".wav")
        if path.is_symlink() or not path.is_file():
            parser.error(f"Missing regular recording for {word}")
        samples = read_wav(str(path))
        if not args.ready:
            samples = condition(samples)
        if not any(samples):
            parser.error(f"Empty recording for {word}")
        clips[word] = samples
    write_pack(clips, args.o)


if __name__ == "__main__":
    main()
