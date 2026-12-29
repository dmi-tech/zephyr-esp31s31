#!/usr/bin/env python3
"""Produce a private, offline provisioning record. Never open a serial port."""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import zlib

from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding


def encode(data, token, cert):
    def field(key, length, minimum=1):
        raw = data.get(key, "").encode()
        if not minimum <= len(raw) < length or b"\0" in raw:
            raise ValueError(key)
        return raw.ljust(length, b"\0")

    if not re.fullmatch(rb"[0-9a-f]{64}", token):
        raise ValueError("Expected a per-robot token")
    if not re.fullmatch(r"[a-z0-9.-]{1,127}", data["host"]):
        raise ValueError("Invalid host")
    if data["activity"] == 1 and not data["language"]:
        raise ValueError("English lesson requires English")
    choices = {"mode": 2, "idle": 64, "tint": 5, "style": 2, "voice": 3,
               "speed": 4, "language": 1, "activity": 2, "volume": 100, "subtitles": 175}
    for name, upper in {**choices, "port": 65535}.items():
        minimum = 128 if name == "subtitles" else int(name in ("idle", "port"))
        if type(data[name]) is not int or not minimum <= data[name] <= upper:
            raise ValueError(name)
    if data["network"] not in ("ethernet", "wifi"):
        raise ValueError("network")
    wifi = data["network"] == "wifi"
    if not wifi and (data.get("ssid") or data.get("password")):
        raise ValueError("Ethernet records must omit Wi-Fi secrets")
    if not 0 < len(cert) <= 3072:
        raise ValueError("CA length")
    record = (struct.pack(">4sHH", b"S31P", data["port"], len(cert))
              + bytes(data[name] for name in choices)
              + field("host", 128) + token + b"\0" + field("ssid", 33, int(wifi))
              + field("password", 64, 8 if wifi else 0) + cert.ljust(3072, b"\0"))
    return record + struct.pack(">I", zlib.crc32(record))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("config", "token", "ca", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    opts = p.parse_args()
    for path in (opts.config, opts.token, opts.output):
        if (path.is_symlink() or any((d / ".git").exists() for d in path.resolve().parents)
                or (path.exists() and path.stat().st_mode & 0o077)):
            p.error("Private files outside source control required")
    cert = x509.load_pem_x509_certificate(opts.ca.read_bytes())
    if not cert.extensions.get_extension_for_class(x509.BasicConstraints).value.ca:
        p.error("A CA certificate is required")
    record = encode(json.loads(opts.config.read_bytes()), opts.token.read_bytes().strip(),
                    cert.public_bytes(Encoding.DER))
    with os.fdopen(os.open(opts.output, os.O_CREAT | os.O_WRONLY | os.O_EXCL, 0o600), "wb") as f:
        f.write(record)


if __name__ == "__main__":
    main()
