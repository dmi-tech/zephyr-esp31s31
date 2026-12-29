#!/usr/bin/env python3
"""Generate a CRC-protected rollback journal bound to three MCUboot images."""

from __future__ import annotations

import argparse
from pathlib import Path
import struct
import sys
import tempfile
import zlib

from mcuboot_image_fingerprint import InvalidImage, fingerprint


ROLLBACK_MAGIC = 0x45465242
ROLLBACK_SCHEMA = 5
ROLLBACK_SEQUENCE = 2
ROLLBACK_MODE_MONITORING = 1
FACTORY_EPOCH_TAG = b"DMI-FCTY1\0"
RECORD = struct.Struct("<IHHIIBBBB32s32s32s128sBB10s")
CRC_OFFSET = 12


def build_record(active: bytes, lkg: bytes, vault: bytes) -> bytes:
    if len({active, lkg, vault}) != 3:
        raise InvalidImage("active, LKG, and vault must have distinct signed image identities")
    record = bytearray(
        RECORD.pack(
            ROLLBACK_MAGIC,
            ROLLBACK_SCHEMA,
            RECORD.size,
            ROLLBACK_SEQUENCE,
            0,
            ROLLBACK_MODE_MONITORING,
            0,
            0,
            0,
            active,
            lkg,
            vault,
            bytes(128),
            0,
            0,
            FACTORY_EPOCH_TAG,
        )
    )
    struct.pack_into("<I", record, CRC_OFFSET, zlib.crc32(record))
    return bytes(record)


def write_atomic(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
        temporary.write(data)
        temporary.flush()
        temporary_path = Path(temporary.name)
    temporary_path.chmod(0o600)
    temporary_path.replace(path)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--active", required=True, type=Path)
    parser.add_argument("--lkg", required=True, type=Path)
    parser.add_argument("--vault", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        active = fingerprint(args.active)
        lkg = fingerprint(args.lkg)
        vault = fingerprint(args.vault)
        record = build_record(active, lkg, vault)
        write_atomic(args.output, record)
    except (OSError, InvalidImage) as error:
        print(f"error: invalid MCUboot image: {error}", file=sys.stderr)
        return 2
    print(
        f"active={active.hex()} lkg={lkg.hex()} vault={vault.hex()} "
        f"journal_sha256_bound=1 bytes={len(record)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
