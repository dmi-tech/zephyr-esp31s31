#!/usr/bin/env python3
"""Resolve reviewed firmware combinations; delegate execution to existing builders."""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CATALOG = ROOT / "config/firmware-catalog.json"
TOKEN = re.compile(r"[a-zA-Z0-9_-]+")
SELECTORS = {"DMIS31_PROFILE"}


def expected_route(entry):
    """Constrain manifest metadata to combinations the existing builders implement."""
    target, app, profile, channel = (
        entry["target"], entry["app"], entry["profile"], entry["channel"]
    )
    board = "dmis31/esp32s31/hpcore"
    sessions = {"robot-companion", "robot-qspi", "robot-wifi", "robot-mini",
                "robot-qspi-touch", "robot-edge"}
    robot = profile in sessions | {"board-check", "board-diagnostics", "board-ethernet", "board-lcd", "robot-turns", "robot-panel", "robot-demo"}
    if not robot and profile not in {s + "-ota" for s in sessions | {"robot-dialogue"}}:
        raise ValueError("unknown DMIS31 configuration")
    if (entry["id"] != f"dmis31-{profile}" or app != "device_runtime"
            or channel != "default" or target != ("dmis31-robot" if robot else "dmis31-ota")):
        raise ValueError("unsupported DMIS31 runtime or profile")
    return (board, {"DMIS31_PROFILE": profile}, f"apps/device_runtime/profiles/{profile}/profile.conf",
            f"build/dmis31/{profile}", None)


def validate(document, root=ROOT):
    if not isinstance(document, dict) or document.get("schema_version") != 1:
        raise ValueError("unsupported catalog schema_version")
    entries = document.get("firmwares")
    if not isinstance(entries, list) or not entries:
        raise ValueError("firmwares must be a nonempty list")
    ids, combinations, outputs = set(), set(), set()
    required = {"id", "board", "app", "profile", "channel", "target", "env", "config", "output"}
    for entry in entries:
        if not isinstance(entry, dict) or not required <= entry.keys() or entry.keys() - required - {"companion"}:
            raise ValueError("invalid firmware entry fields")
        for key in ("id", "app", "profile", "channel", "target"):
            if not isinstance(entry[key], str) or not TOKEN.fullmatch(entry[key]):
                raise ValueError(f"invalid {key}")
        expected = expected_route(entry)
        actual = tuple(entry.get(key) for key in ("board", "env", "config", "output", "companion"))
        if actual != expected:
            raise ValueError(f"{entry['id']}: routing metadata differs from builder contract")
        combination = tuple(entry[key] for key in ("board", "app", "profile", "channel"))
        if entry["id"] in ids or combination in combinations or entry["output"] in outputs:
            raise ValueError(f"{entry['id']}: duplicate ID, combination or output")
        ids.add(entry["id"])
        combinations.add(combination)
        outputs.add(entry["output"])
        application = "apps/device_runtime"
        for relative in (entry["config"], f"{application}/CMakeLists.txt"):
            if not (root / relative).is_file():
                raise ValueError(f"{entry['id']}: missing {relative}")
        if entry.get("companion") and not (root / "apps" / entry["companion"] / "CMakeLists.txt").is_file():
            raise ValueError("missing companion application")
    # A new runtime profile must be explicitly registered, never silently omitted.
    discovered = set((root / "apps/device_runtime/profiles").glob("*/profile.conf"))
    covered = {root / entry["config"] for entry in entries}
    missing = discovered - covered
    if missing:
        raise ValueError("unregistered profiles: " + ", ".join(str(p.relative_to(root)) for p in sorted(missing)))
    return entries


def build_environment(entry, inherited):
    env = dict(inherited)
    for key in SELECTORS:
        value = env.get(key)
        if value and value != entry["env"].get(key):
            raise ValueError(f"{key} conflicts with firmware {entry['id']}; unset it")
    env.update(entry["env"])
    return env


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--list-firmwares", action="store_true")
    action.add_argument("--check-firmwares", action="store_true")
    action.add_argument("--show-firmware", metavar="ID")
    action.add_argument("--firmware", metavar="ID")
    args = parser.parse_args(argv)
    try:
        entries = validate(json.loads(CATALOG.read_text()))
        if args.check_firmwares:
            print(f"OK: {len(entries)} firmware combinations; all runtime profiles registered")
        elif args.list_firmwares:
            print("ID\tBOARD\tAPP\tPROFILE\tCHANNEL")
            for entry in entries:
                print("\t".join(entry[key] for key in ("id", "board", "app", "profile", "channel")))
        else:
            identifier = args.show_firmware or args.firmware
            entry = next((e for e in entries if e["id"] == identifier), None)
            if entry is None:
                raise ValueError(f"unknown firmware {identifier}; use --list-firmwares")
            if args.show_firmware:
                print(json.dumps(entry, indent=2))
            else:
                env = build_environment(entry, os.environ)
                print(f"[FIRMWARE] {entry['id']} -> {entry['output']}", flush=True)
                return subprocess.run(["bash", str(ROOT / "scripts/build_target.sh"), entry["target"]], env=env, cwd=ROOT, check=False).returncode
        return 0
    except (ValueError, OSError) as error:
        print(f"[ERR] {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
