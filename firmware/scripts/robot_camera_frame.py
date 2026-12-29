#!/usr/bin/env python3
"""Encode raw 160x120 Y8 frames from stdin for the opt-in H1 camera adapter."""
import struct
import sys
import zlib

SIZE = 160 * 120


def encode(data):
    if len(data) != SIZE:
        raise ValueError("Expected one 160x120 Y8 frame")
    return b"DQR1" + struct.pack("<I", zlib.crc32(data)) + data


if __name__ == "__main__":
    while frame := sys.stdin.buffer.read(SIZE):
        sys.stdout.buffer.write(encode(frame))
        sys.stdout.buffer.flush()
