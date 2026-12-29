#!/usr/bin/env python3
"""Materialize an expiring, single-pair dialogue check for a signed build."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import time


def private(path):
    if (not path.is_absolute() or path.resolve() != path or not path.is_file()
            or path.stat().st_uid != os.getuid() or path.stat().st_mode & 0o077
            or path.parent.stat().st_mode & 0o077
            or any((p / ".git").exists() for p in path.parents)):
        raise ValueError("Expected private acceptance inputs outside Git")
    return path


RATE = 16000
PERIOD = RATE // 50


def acoustic_settings(cfg, turns):
    limits = {"tone_frames": (6, 12), "gap_frames": (5, 10), "amplitude": (1000, 12000),
              "target_level": (400, 5000), "gain_limit": (1, 64)}
    if (not isinstance(cfg, dict) or set(cfg) != set(limits) | {"notes"}
            or any(type(cfg[k]) is not int or not lo <= cfg[k] <= hi
                   for k, (lo, hi) in limits.items())):
        raise ValueError("Invalid acoustic envelope")
    required = (cfg["tone_frames"] - 1) // 2
    if cfg["gap_frames"] < cfg["tone_frames"] - required:
        raise ValueError("Acoustic gap too short for marker drain")
    rows = cfg["notes"]
    if (not isinstance(rows, list) or len(rows) != turns
            or any(not isinstance(row, list) or not 5 <= len(row) <= 8
                   or len(row) != len(rows[0])
                   or any(type(hz) is not int or not 650 <= hz <= 2800 or hz % 50 for hz in row)
                   or any(abs(a-b) < 200 for i, a in enumerate(row) for b in row[:i])
                   for row in rows)
            or any(sum(a != b for a, b in zip(row, prior)) < 3
                   for i, row in enumerate(rows) for prior in rows[:i])):
        raise ValueError("Expected distinct, separated per-turn markers")
    yield f'#define CHECK_PERIOD {PERIOD}'
    for key in ("tone_frames", "gain_limit", "target_level"):
        yield f'#define CHECK_{key.upper()} {cfg[key]}'
    yield f'static const float check_bins[][{len(rows[0])}] = {{'
    for row in rows:
        yield '{' + ','.join(f'{2*math.cos(math.tau*hz/RATE):.9f}f' for hz in row) + '},'
    yield '};'


def marked_pcm(cfg, index, speech):
    """Speaker side only. Ramp both ends of each diagnostic tone."""
    size = cfg["tone_frames"] * PERIOD
    ramp = PERIOD // 4
    pcm = bytearray()
    for hz in cfg["notes"][index]:
        for i in range(size):
            level = cfg["amplitude"] * min(ramp, i, size-1-i) / ramp
            pcm.extend(struct.pack("<h", round(level * math.sin(math.tau * hz * i / RATE))))
    return bytes(pcm) + bytes(2 * cfg["gap_frames"] * PERIOD) + speech


def generate(plan, version, now, *, acoustic=False):
    if private(plan).stat().st_size > 4096:
        raise ValueError("Oversized check")
    data = json.loads(plan.read_bytes())
    if (set(data) - {"expectations", "expect_pose_change", "acoustic"} != {"target", "expires", "version", "fixtures"}
            or acoustic != ("acoustic" in data)
            or type(data.get("expect_pose_change", False)) is not bool
            or not re.fullmatch(r"[0-9a-f]{64}", data["target"])
            or version != data["version"] or not re.fullmatch(r"[0-9]+[.][0-9]+[.][0-9]+", version)
            or type(data["expires"]) != int or not now < data["expires"] <= now + 7200
            or not isinstance(data["fixtures"], list) or not 2 <= len(data["fixtures"]) <= 4):
        raise ValueError("Invalid acceptance scope")
    # The image contains a version-bound commitment, never the pairing secret.
    target = hashlib.sha256(bytes.fromhex(data["target"]) + version.encode("ascii")).digest()
    out = [f'#define CHECK_START {now}LL', f'#define CHECK_END {data["expires"]}LL',
           f'#define CHECK_POSE_CHANGE {int(data.get("expect_pose_change", False))}',
           f'#define CHECK_VERSION "{version}"',
           'static const uint8_t check_target[] = {' + ','.join(map(str, target)) + '};']
    clips = []
    rules = data.get("expectations")
    if "expectations" in data and (not isinstance(rules, list) or len(rules) != len(data["fixtures"])):
        raise ValueError("Expected a rule for every fixture")
    if acoustic:
        if not rules:
            raise ValueError("Acoustic checks require transcript and reply expectations")
        out.extend(acoustic_settings(data["acoustic"], len(rules)))
    for i, name in enumerate(data["fixtures"]):
        if not re.fullmatch(r"[a-zA-Z0-9_-]+[.]pcm", name):
            raise ValueError("Expected a PCM fixture basename")
        path = private(plan.parent / name)
        # Same PCM16 mono format as the voice session. Pad the last period in RAM.
        if not 640 <= path.stat().st_size <= 16000 * 2 * 8 or path.stat().st_size % 2:
            raise ValueError("Invalid clip length")
        samples = list(v for v, in struct.iter_unpack("<h", path.read_bytes()))
        if max(samples) == min(samples):
            raise ValueError("Constant clip")
        if not acoustic:
            out.append(f'static const int16_t clip{i}[] = {{')
            out.extend(','.join(map(str, samples[j:j+32])) + ',' for j in range(0, len(samples), 32))
            out.append('};')
        suffix = "NULL, NULL"
        if rules is not None:
            rule = rules[i]
            if not isinstance(rule, dict) or set(rule) != {"input", "output"}:
                raise ValueError("Expected input and output terms")
            for direction in ("input", "output"):
                terms = rule[direction]
                if (not isinstance(terms, list) or not 1 <= len(terms) <= 16
                        or any(not isinstance(t, str) or not t.strip() or t != t.strip()
                               or len(t.encode()) > 128 or not t.isprintable() for t in terms)):
                    raise ValueError("Invalid matching terms")
                encoded = ",".join(json.dumps(t, ensure_ascii=False) for t in terms)
                out.append(f'static const char *const {direction}{i}[] = {{{encoded},NULL}};')
            suffix = f"input{i}, output{i}"
        if acoustic:
            # No synthetic samples in the robot. Allow the short guard gap
            # plus two periods of capture skew. Later packets contain zeros.
            length = len(samples) + PERIOD * (data["acoustic"]["gap_frames"] + 2)
            clips.append(f'{{NULL, {length}, {suffix}}}')
        else:
            clips.append(f'{{clip{i}, ARRAY_SIZE(clip{i}), {suffix}}}')
    out.append('static const struct check_clip clips[] = {' + ','.join(clips) + '};')
    return '\n'.join(out) + '\n'


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("output", type=Path)
    params = args.parse_args()
    params.output.write_text(generate(Path(os.environ["DMIS31_AUDIO_CHECK_PLAN"]),
                                      os.environ["OTAFLEET_RELEASE_VERSION"], int(time.time()),
                                      acoustic=os.environ.get("DMIS31_ACOUSTIC_CHECK") == "1"))
