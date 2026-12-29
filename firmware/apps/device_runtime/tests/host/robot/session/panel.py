#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare the robot-turns LVGL output to the S31 SPI wire image on native_sim."""

import argparse
import os
import re
import runpy
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
FW = HERE.parents[5]
CASES = ("dialogue", "brief", "stop", "reconnect", "no_subtitles", "slow", "gap", "empty", "repeat")
DISPLAY_SETTINGS = (
    "DMIS31_UI_POLL_MS", "LV_DEF_REFR_PERIOD", "LV_Z_FLUSH_THREAD_PRIORITY",
    "MAIN_THREAD_PRIORITY", "DMIS31_PLAYBACK_PREROLL", "DMIS31_AUDIO_THREAD_PRIORITY",
    "DMIS31_SESSION_THREAD_PRIORITY", "DMIS31_OUTPUT_FRAMES", "DMIS31_SPEAKER_BLOCKS",
)


def display_timing(build):
    """Copy only timing, queue and SPI settings, never the production config."""
    zephyr = build / "device_runtime/zephyr"
    config = (zephyr / ".config").read_text().splitlines()
    for flag in ("ST7796S", "DMIS31_AUTO_UPDATE", "DMIS31_TURN_AUDIO"):
        if f"CONFIG_{flag}=y" not in config:
            raise ValueError("Expected the signed dialogue build")
    settings = []
    for key in DISPLAY_SETTINGS:
        value, = (v for v in config if re.fullmatch(rf"CONFIG_{key}=[0-9]+", v))
        settings.append(value)
    tree = (zephyr / "zephyr.dts").read_text()
    panel, = re.findall(r"panel:\s*display@0\s*\{([^{}]+)\};", tree)
    value, = re.findall(r"mipi-max-frequency\s*=\s*<\s*(0x[a-fA-F0-9]+|[0-9]+)\s*>", panel)
    hz = str(int(value, 0))
    runpy.run_path(str(FW / "scripts/diagnostic_config.py"))["check_panel_clock"](hz)
    return hz, settings


def build(folder, *, spi=False, timing=None):
    hz, settings = timing or ("", [])
    schedule = ""
    if settings:
        folder.parent.mkdir(parents=True, exist_ok=True)
        schedule = folder.parent / "panel-timing.conf"
        schedule.write_text("\n".join(settings) + "\n")
    env = dict(
        os.environ,
        ZEPHYR_BASE=str(FW.parent / "zephyr"),
        ZEPHYR_TOOLCHAIN_VARIANT="host",
    )
    subprocess.run(
        [
            "west",
            "build",
            "-b",
            "native_sim/native/64",
            "--no-sysbuild",
            "-o=-j3",
            "-d",
            folder,
            HERE,
            "--",
            "-DDMI_PANEL_TEST=ON",
            f"-DDMI_PANEL_SPI={'ON' if spi else 'OFF'}",
            f"-DDMI_PANEL_HZ={hz}",
            f"-DDMI_PANEL_SCHEDULE={schedule}",
        ],
        cwd=FW,
        env=env,
        check=True,
        timeout=300,
    )
    conf = set((folder / "zephyr/.config").read_text().splitlines())
    require = {
        "CONFIG_" + name + "=y"
        for name in (
            "ARCH_POSIX",
            "DMIS31_TURN_AUDIO",
            "LVGL",
            "LV_COLOR_FORMAT_RGB565_SWAPPED",
            "LV_Z_DOUBLE_VDB",
            "LV_Z_FLUSH_THREAD",
        )
    }
    if spi:
        require.update(
            "CONFIG_" + name + "=y"
            for name in ("ST7796S", "MIPI_DBI_SPI", "SPI_EMUL", "PWM_FAKE", "GPIO_EMUL")
        )
    require.update(settings)
    if not require <= conf or "CONFIG_NETWORKING=y" in conf:
        raise RuntimeError(f"Invalid simulation profile, missing {require - conf}")
    return folder / "zephyr/zephyr.exe"


def check_fault(case, result):
    """A crash, timeout or unrelated startup rejection cannot pass a fault case."""
    log = result.stdout
    if result.returncode != 1 or "FAIL " not in log:
        raise RuntimeError(f"Uncaught panel fault {case}: {log[-500:]}")
    if case == "black":
        if "enabled=1 coverage=0 left=0 right=0" not in log:
            raise RuntimeError(f"Missing blank panel detection: {log[-500:]}")
    elif case == "short":
        sizes = re.search(r"SPI_INCOMPLETE expected=(\d+) received=(\d+)", log)
        if not sizes or int(sizes[1]) != int(sizes[2]) + 1:
            raise RuntimeError(f"Missing length check: {log[-500:]}")
    else:
        report = re.search(
            r"BOOT (\d+)x(\d+) enabled=1 coverage=(\d+) left=(\d+) right=(\d+)",
            log,
        )
        if not report:
            raise RuntimeError(f"Missing coverage check: {log[-500:]}")
        width, height, count, left, right = map(int, report.groups())
        if not (0 < count < width * height and left and right):
            raise RuntimeError(f"Invalid partial-panel control: {log[-500:]}")
    print(f"PASS {case} (panel fault rejected)")


def run(exe, output, *, reference=None):
    compared = 0
    faults = ("short", "missing", "repeat_band") if reference else ()
    for case in (*CASES, "black", *faults):
        with tempfile.TemporaryDirectory() as temp:
            env = {"SIM_SCENARIO": case}
            if case == "slow":
                env["S31_TIMED"] = "1"
            if case in faults:
                env["SIM_SCENARIO"] = "dialogue"
                env["S31_SPI_FAULT"] = case
            elif case == "black":
                env["S31_DROP_PIXELS"] = "1"
            else:
                env["S31_EXPORT"] = "1"
            result = subprocess.run(
                [exe, "-no-rt"],
                check=False,
                cwd=temp,
                env=env,
                timeout=45,
                text=True,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            log = result.stdout
            if (
                reference
                and "SPI reset=1 rgb565=1 landscape=1 display_on=2 pwm=" not in log
            ):
                raise RuntimeError(f"Display startup not observed: {log[-500:]}")
            if case == "black" or case in faults:
                check_fault(case, result)
                continue
            if result.returncode or f"PASS {case} " not in log:
                raise RuntimeError(log[-1000:])
            print(log.strip())
            dest = output / case
            dest.mkdir(parents=True, exist_ok=True)
            pictures = ["idle", "listening", "thinking", "first", "muted"]
            if case != "stop":
                pictures.append("second")
            if case == "reconnect":
                pictures.append("offline")
            seen = set()
            for picture in pictures:
                file = Path(temp) / (picture + ".rgb565be")
                data = file.read_bytes()
                if len(data) != 480 * 320 * 2 or not any(data):
                    raise RuntimeError(f"{case}: missing LCD pixels for {picture}")
                if picture not in ("muted", "second") and data in seen:
                    raise RuntimeError(f"{case}: frozen LCD at {picture}")
                if reference:
                    if data != (reference / case / file.name).read_bytes():
                        raise RuntimeError(f"{case}: SPI image differs at {picture}")
                    compared += 1
                seen.add(data)
                (dest / file.name).write_bytes(data)
            (dest / "result.log").write_text(log)
    if reference:
        print(
            f"PASS SPI {compared} RGB565X snapshots match the direct display byte for byte"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "output", type=Path, help="local test build and proof directory"
    )
    parser.add_argument(
        "--dialogue-build", type=Path,
        help="Match SPI clock and UI scheduling to a resolved dialogue sysbuild",
    )
    parser.add_argument(
        "--compare-spi",
        action="store_true",
        help="Also build the S31 display drivers and compare reconstructed SPI images",
    )
    args = parser.parse_args()
    folder = args.output.resolve()
    timing = display_timing(args.dialogue_build) if args.dialogue_build else None
    if timing:
        print("Panel timing", *timing, flush=True)
    direct = folder / "proof/turns"
    run(build(folder / "turns", timing=timing), direct)
    if args.compare_spi:
        run(build(folder / "spi", spi=True, timing=timing), folder / "proof/spi", reference=direct)
