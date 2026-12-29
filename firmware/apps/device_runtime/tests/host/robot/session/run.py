#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the real Zephyr companion threads against scripted audio and R1 peers."""

import os
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[5]
CASES = (
    "queued",
    "repeated",
    "pause",
    "outage",
    "mute",
    "unreachable",
    "expired",
    "interrupted",
    "idle",
    "offline",
    "delayed",
    "barge",
    "last",
    "revoked",
    "refused",
    "cancel_denied",
    "busy",
    "lesson_cards", "lesson_story", "lesson_repeat", "lesson_quiz",
    "lesson_cancel", "lesson_timeout", "lesson_missing", "lesson_silence", "lesson_captions",
)


def check(turns=False):
    with tempfile.TemporaryDirectory(prefix="dmis31-session-") as temp:
        build = Path(temp) / "build"
        env = dict(
            os.environ,
            ZEPHYR_BASE=str(ROOT.parent / "zephyr"),
            ZEPHYR_TOOLCHAIN_VARIANT="host",
        )
        subprocess.run(
            [
                "west",
                "build",
                "-o=-j6",
                "-b",
                "native_sim/native/64",
                "--no-sysbuild",
                "-d",
                build,
                HERE,
                *(["--", "-DCONFIG_DMIS31_TURN_AUDIO=y"] if turns else []),
            ],
            cwd=ROOT,
            env=env,
            check=True,
            timeout=240,
        )
        conf = (build / "zephyr/.config").read_text().splitlines()
        if ("CONFIG_DMIS31_TURN_AUDIO=y" in conf) != turns:
            raise SystemExit("Unexpected audio mode in the resolved build")
        print("Audio mode", "turns" if turns else "duplex", flush=True)
        errors = []
        for name in CASES:
            # Voice barge-in requires simultaneous capture and playback.
            if turns and name in ("barge", "cancel_denied"):
                continue
            result = subprocess.run(
                [build / "zephyr/zephyr.exe", "-no-rt"],
                cwd=temp,
                env=dict(env, SIM_SCENARIO=name),
                timeout=30,
                capture_output=True,
                text=True,
                check=False,
            )
            log = result.stdout + result.stderr
            if result.returncode or f"PASS {name} " not in log:
                errors.append(name)
                print(log[-1100:])
            else:
                print(
                    next(line for line in log.splitlines() if f"PASS {name} " in line)
                )
        if errors:
            raise SystemExit(f"Session failures: {', '.join(errors)}")


if __name__ == "__main__":
    check()
    check(turns=True)
