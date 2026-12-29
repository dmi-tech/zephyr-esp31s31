#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise Zephyr's upload code and MCUboot on private native_sim flash files."""

import argparse
import hashlib
import json
import os
import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parents[3]
ROOT = RUNTIME.parents[1]
TOP = ROOT.parent
sys.path.insert(0, str(ROOT / "scripts"))
from firmware_catalog import CATALOG, validate
from package_dmis31 import MAX_IMAGE, metadata

BOOT = TOP / "bootloader/mcuboot/boot/zephyr"
FLASH, PRIMARY, SLOT = 0x1000000, 0x20000, 0x7C0000
END = PRIMARY + 2 * SLOT


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def execute(args, cwd, env=None, timeout=120):
    result = subprocess.run(
        args,
        cwd=cwd,
        env=env,
        text=True,
        timeout=timeout,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    require(result.returncode == 0, f"{args[0]} failed\n{result.stdout[-3000:]}")
    return result.stdout


def build(work, name, source, *options):
    build_dir = work / name
    env = dict(
        os.environ, ZEPHYR_BASE=str(TOP / "zephyr"), ZEPHYR_TOOLCHAIN_VARIANT="host"
    )
    execute(
        [
            "west",
            "build",
            "-o=-j6",
            "-b",
            "native_sim/native/64",
            "--no-sysbuild",
            "-d",
            build_dir,
            source,
            "--",
            *options,
        ],
        ROOT,
        env,
        timeout=300,
    )
    return build_dir / "zephyr/zephyr.exe"


class Simulation:
    def __init__(self, work, boot, entry, *, baseline=None, candidate=None):
        self.work = work
        self.boot = boot
        self.profile = entry["id"]
        app = ROOT / entry["output"] / "device_runtime/zephyr"
        self.source = app / "zephyr.bin"
        signed = (app / "zephyr.signed.bin").read_bytes()
        metadata(signed, self.profile)
        header = app / "include/generated/zephyr/app_version.h"
        version = struct.unpack_from("<BBH", signed, 20)
        if baseline is None:
            major, minor, patch = version
            require(patch < 65535, "Choose a higher test version")
            self.old = f"{major}.{minor}.{patch}"
            self.new = f"{major}.{minor}.{patch + 1}"
            self.current = self.sign(self.old, self.profile)
            self.next = self.sign(self.new, self.profile)
        else:
            # Exercise the exact signed bytes, including skipped releases.
            # Only the running image version enters the simulated writer.
            self.current = baseline.read_bytes()
            metadata(self.current, self.profile)
            previous = struct.unpack_from("<BBH", self.current, 20)
            require(previous < version, "release version must increase")
            require(candidate.read_bytes() == signed, "package differs from build")
            self.old, self.new = (".".join(map(str, v)) for v in (previous, version))
            self.next = signed
            header = work / "installed.h"
            header.write_text(
                f"#define APP_VERSION_MAJOR {previous[0]}\n"
                f"#define APP_VERSION_MINOR {previous[1]}\n"
                f"#define APP_PATCHLEVEL {previous[2]}\n"
            )
        self.writer = build(
            work,
            "writer",
            HERE,
            f"-DRECOVERY_PROFILE={self.profile}",
            f"-DRECOVERY_VERSION_HEADER={header}",
            f"-DDTC_OVERLAY_FILE={HERE}/geometry.overlay",
            f"-DEXTRA_CONF_FILE={RUNTIME}/config/robot_update.conf",
        )
        self.flash = work / "sim.bin"
        # Guard ROM, bootloader, sys, LP slots, settings and coredump with non-erased bytes.
        self.prefix = bytes([0xA5]) * PRIMARY
        self.suffix = bytes([0x5A]) * (FLASH - END)
        self.fresh = (
            self.prefix
            + self.current
            + b"\xff" * (2 * SLOT - len(self.current))
            + self.suffix
        )
        self.calls = 0

    def sign(self, version, profile):
        execute(
            [
                "imgtool",
                "sign",
                "--key",
                "ephemeral.pem",
                "--version",
                version,
                "--header-size",
                "32",
                "--slot-size",
                str(SLOT),
                "--align",
                "4",
                "--custom-tlv",
                "0xa0",
                profile,
                self.source,
                "candidate.bin",
            ],
            self.work,
        )
        return (self.work / "candidate.bin").read_bytes()

    def run(self, op, *expected, cancel=False, cut=None):
        executable = self.boot if op == "boot" else self.writer
        env = {k: v for k, v in os.environ.items() if not k.startswith("SIM_")}
        env["SIM_OP"] = op
        if cancel:
            env["SIM_CANCEL"] = "1"
        if cut:
            env["SIM_CUT_AFTER"] = str(cut)
            expected = ("interrupted",)
        log = execute(
            [executable, f"-flash={self.flash}", "-stop_at=10"],
            self.work,
            env,
            timeout=15,
        )
        actual = [s[4:] for s in log.splitlines() if s.startswith("SIM ")]
        require(tuple(actual) == expected, f"{op}: expected {expected}\n{log}")
        image = self.flash.read_bytes()
        require(
            len(image) == FLASH
            and image[:PRIMARY] == self.prefix
            and image[END:] == self.suffix,
            f"{op}: out-of-slot write",
        )
        if op == "boot" and not cut:
            selected = self.next if expected == (f"boot {self.new}",) else self.current
            require(
                image[PRIMARY : PRIMARY + len(selected)] == selected,
                "primary image mismatch",
            )
        if op == "write" and "accepted" in expected:
            start = PRIMARY + SLOT
            target = (self.work / "download").read_bytes()[36:]
            require(
                image[start : start + len(target)] == target, "secondary image mismatch"
            )
        self.calls += 1

    def packet(self, blob, size=None, digest=None):
        size = len(blob) if size is None else size
        digest = hashlib.sha256(blob).digest() if digest is None else digest
        (self.work / "download").write_bytes(struct.pack(">I", size) + digest + blob)

    def check(self, other=None):
        idle, pending, trial = (
            "state confirmed swap 1",
            "state confirmed swap 2",
            "state trial swap 4",
        )
        old, new = f"boot {self.old}", f"boot {self.new}"
        self.flash.write_bytes(self.fresh)
        self.run("boot", old)
        self.run("status", idle)
        invalid = [
            ("same version", self.current, {}),
            ("wrong digest", self.next, {"digest": bytes(32)}),
            ("truncated", self.next[:1500], {"size": len(self.next)}),
            ("oversized", self.next[:100], {"size": MAX_IMAGE + 1}),
            ("short", b"bad", {}),
        ]
        if other is not None:
            invalid.append(("different device", self.sign(self.new, other), {}))
        for name, blob, kwargs in invalid:
            self.packet(blob, **kwargs)
            self.run("write", "refused", idle)
            self.run("boot", old)
        self.packet(self.next)
        self.run("write", "refused", idle, cancel=True)
        self.run("boot", old)
        self.run("write", cut=256000)
        self.run("boot", old)
        # A valid transport digest cannot replace the bootloader signature check.
        self.packet(self.next[:-1] + bytes([self.next[-1] ^ 1]))
        self.run("write", "accepted", pending)
        self.run("boot", old)
        self.run("status", idle)

        self.packet(self.next)
        self.run("write", "accepted", pending)
        self.run("write", "refused", pending)
        ready = self.flash.read_bytes()
        self.run("boot", new)
        self.run("write", "refused", trial)
        self.run("confirm", idle)
        self.run("boot", new)
        self.run("status", idle)
        # Reboot without confirmation, with and without interrupted forward/reverse moves.
        for cut in (None, 256000, 4194304, 7340032):
            self.flash.write_bytes(ready)
            if cut:
                self.run("boot", cut=cut)
            self.run("boot", new)
            self.run("status", trial)
            if cut:
                self.run("boot", cut=cut)
            self.run("boot", old)
            self.run("status", idle)
            before_retry = self.flash.read_bytes()
            self.run("write", "refused", idle)
            require(self.flash.read_bytes() == before_retry, "reverted update was replayed")
        print(
            f"PASS {self.profile}: {self.calls} runs, {self.old} -> {self.new}, "
            "confirmation, rollback, invalid updates, 7 cuts, guard regions intact",
            flush=True,
        )


def bootloader(work, public_key=None):
    require(
        not any((p / ".git").exists() for p in work.parents),
        "use TMPDIR outside Git",
    )
    if public_key is None:
        execute(["imgtool", "keygen", "-k", "ephemeral.pem", "-t", "rsa-2048"], work)
        execute(
            ["imgtool", "getpub", "-k", "ephemeral.pem", "-e", "pem", "-o", "test.pub"],
            work,
        )
    else:
        pub = public_key.read_bytes()
        require(pub.startswith(b"-----BEGIN PUBLIC KEY-----"), "public key required")
        (work / "test.pub").write_bytes(pub)
    return build(
        work,
        "boot",
        BOOT,
        f"-DDTC_OVERLAY_FILE={HERE}/geometry.overlay;{BOOT}/app.overlay",
        f"-DCONF_FILE={HERE}/boot.conf",
        f"-DCMAKE_PROJECT_MCUboot_INCLUDE={HERE}/fixture.cmake",
        f'-DCONFIG_BOOT_SIGNATURE_KEY_FILE="{work}/test.pub"',
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--signed-pair", nargs=3, type=Path,
                        metavar=("BASELINE", "CANDIDATE", "PUBLIC_KEY"))
    args = parser.parse_args()
    entries = [
        e
        for e in validate(json.loads(CATALOG.read_bytes()))
        if e["target"] == "dmis31-ota"
    ]
    require(len(entries) >= 2, "need separate OTA profiles for target checks")
    os.umask(0o077)
    with TemporaryDirectory(prefix="dmis31-recovery-") as directory:
        work = Path(directory)
        if args.signed_pair:
            from check_dmis31 import check

            baseline, candidate, key = args.signed_pair
            (entry,) = [e for e in entries if e["profile"] == "robot-dialogue-ota"]
            print(check(entry, key, {}), flush=True)
            boot = bootloader(work, key)
            Simulation(work, boot, entry, baseline=baseline, candidate=candidate).check()
            return
        boot = bootloader(work)
        for entry in entries:
            other = next(e["id"] for e in entries if e["id"] != entry["id"])
            Simulation(work, boot, entry).check(other)


if __name__ == "__main__":
    main()
