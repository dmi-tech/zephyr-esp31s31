#!/usr/bin/env python3
"""Verify an OTA image with a trusted public key and prepare an offline release."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory

from firmware_catalog import CATALOG, validate

MAX_IMAGE = 7936 * 1024 - 0x8000


def metadata(blob, profile):
    if not 128 <= len(blob) <= MAX_IMAGE:
        raise ValueError("Image is outside the OTA slot budget")
    magic, _, header, protected, size = struct.unpack_from("<IIHHI", blob)
    name = profile.encode("ascii")
    tag = struct.pack("<HHHH", 0x6908, 8 + len(name), 0xA0, len(name)) + name
    if (magic != 0x96F3B83D or header != 32 or protected != len(tag)
            or not blob.startswith(tag, header + size)):
        raise ValueError("Wrong MCUboot image or protected firmware ID")
    return {"profile": profile, "sha256": hashlib.sha256(blob).hexdigest(), "bytes": len(blob)}


def package(build, key, output):
    catalog = validate(json.loads(CATALOG.read_bytes()))
    profile = "dmis31-" + build.name
    if not any(row["id"] == profile and row["target"] == "dmis31-ota" for row in catalog):
        raise ValueError("Only registered OTA builds may be distributed")
    if not 0 < (build / "mcuboot/zephyr/zephyr.bin").stat().st_size <= 56 * 1024:
        raise ValueError("Bootloader exceeds the MCUboot partition")
    if (output.exists() or output.is_symlink() or not output.parent.is_dir()
            or output.parent.stat().st_mode & 0o077
            or any((d / ".git").exists() for d in output.resolve().parents)):
        raise ValueError("Choose a new directory in private storage outside source control")
    blob = (build / "device_runtime/zephyr/zephyr.signed.bin").read_bytes()
    doc = metadata(blob, profile)
    with TemporaryDirectory(dir=output.parent) as location:
        staging = Path(location)
        image = staging / "zephyr.signed.bin"
        image.write_bytes(blob)
        image.chmod(0o600)
        subprocess.run(["imgtool", "verify", "-k", str(key), str(image)], check=True, timeout=30)
        record = staging / "release.json"
        record.write_text(json.dumps(doc, indent=2) + "\n")
        record.chmod(0o600)
        output.mkdir(mode=0o700)
        # Make the manifest visible last. Never replace an existing approval.
        try:
            os.link(image, output / image.name)
            os.link(record, output / record.name)
        except OSError:
            (output / image.name).unlink(missing_ok=True)
            output.rmdir()
            raise
    return doc


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "key", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    os.umask(0o077)
    print(json.dumps(package(args.build, args.key, args.out)))
