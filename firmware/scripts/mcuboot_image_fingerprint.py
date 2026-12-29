#!/usr/bin/env python3
"""Fail-closed MCUboot signed-image identity checks for factory flashing."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct
import sys


IMAGE_MAGIC = {0x96F3B83D, 0x96F3B83C}
TLV_MAGIC = 0x6907
PROTECTED_TLV_MAGIC = 0x6908
SHA256_TLV = 0x0010
HEADER_SIZE = 32


class InvalidImage(ValueError):
    """The input does not contain one bounded SHA-256 MCUboot identity."""


def _bounded(data: bytes, offset: int, length: int, what: str) -> memoryview:
    if offset < 0 or length < 0 or offset > len(data) or length > len(data) - offset:
        raise InvalidImage(f"{what} is outside the image")
    return memoryview(data)[offset : offset + length]


def fingerprint(path: Path) -> bytes:
    data = path.read_bytes()
    header = _bounded(data, 0, HEADER_SIZE, "header")
    magic, = struct.unpack_from("<I", header, 0)
    if magic not in IMAGE_MAGIC:
        raise InvalidImage("bad image magic")
    header_size, protected_size, image_size = struct.unpack_from("<HHI", header, 8)
    if header_size < HEADER_SIZE:
        raise InvalidImage("header is too small")
    _bounded(data, 0, header_size, "header padding")
    _bounded(data, header_size, image_size, "payload")
    hash_end = header_size + image_size
    offset = hash_end
    info = _bounded(data, offset, 4, "TLV info")
    magic, total = struct.unpack_from("<HH", info)
    if magic == PROTECTED_TLV_MAGIC:
        if total != protected_size or total < 4:
            raise InvalidImage("protected TLV size mismatch")
        _bounded(data, offset, total, "protected TLV")
        offset += total
        hash_end += total
        info = _bounded(data, offset, 4, "regular TLV info")
        magic, total = struct.unpack_from("<HH", info)
    elif protected_size != 0:
        raise InvalidImage("protected TLV is missing")
    if magic != TLV_MAGIC or total < 4:
        raise InvalidImage("regular TLV is missing")
    end = offset + total
    _bounded(data, offset, total, "regular TLV")
    offset += 4
    identities: list[bytes] = []
    while offset < end:
        entry = _bounded(data, offset, 4, "TLV entry")
        tlv_type, length = struct.unpack_from("<HH", entry)
        offset += 4
        value = _bounded(data, offset, length, "TLV value")
        if tlv_type == SHA256_TLV:
            if length != 32:
                raise InvalidImage("SHA-256 TLV has the wrong size")
            identities.append(bytes(value))
        offset += length
    if not identities:
        raise InvalidImage("SHA-256 TLV is missing")
    if len(identities) != 1:
        raise InvalidImage("multiple SHA-256 identities are ambiguous")
    if identities[0] != hashlib.sha256(data[:hash_end]).digest():
        raise InvalidImage("SHA-256 identity does not match image contents")
    return identities[0]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--require-different", action="store_true")
    parser.add_argument("primary", type=Path)
    parser.add_argument("recovery", type=Path, nargs="?")
    args = parser.parse_args()
    try:
        primary = fingerprint(args.primary)
        if args.require_different:
            if args.recovery is None:
                parser.error("--require-different requires a recovery image")
            recovery = fingerprint(args.recovery)
            if primary == recovery:
                print("error: primary and recovery have the same signed image identity", file=sys.stderr)
                return 1
            print(f"primary={primary.hex()} recovery={recovery.hex()}")
        else:
            print(primary.hex())
    except (OSError, InvalidImage) as error:
        print(f"error: invalid MCUboot image: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
