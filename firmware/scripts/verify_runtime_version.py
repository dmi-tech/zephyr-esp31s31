#!/usr/bin/env python3
"""Require signed MCUboot version and generated runtime APP version to agree."""
import argparse
from pathlib import Path
import re
import struct


def version_from_header(header):
    macros = {}
    lines = []
    for line in header.read_text().splitlines():
        include = re.fullmatch(
            r'\s*#include\s*<zephyr/((?:otafleet_release|dialogue)_version\.h)>\s*', line)
        if include:
            release = header.with_name(include.group(1))
            if release.is_symlink() or not release.is_file():
                raise ValueError('release customization header is missing')
            lines.extend(release.read_text().splitlines())
        else:
            lines.append(line)
    for line in lines:
        found = re.fullmatch(r'\s*#(define|undef)\s+(APP[A-Z_]*)(?:\s+(.*))?\s*', line)
        if found:
            operation, name, value = found.groups()
            if operation == 'undef':
                macros.pop(name, None)
            else:
                macros[name] = (value or '').strip()
    text = macros.get('APP_VERSION_STRING', '')
    if not re.fullmatch(r'"[0-9]+\.[0-9]+\.[0-9]+"', text):
        raise ValueError('runtime header has no release APP version')
    version = text.strip('"')
    for name, component in zip(('APP_VERSION_MAJOR', 'APP_VERSION_MINOR', 'APP_PATCHLEVEL'), version.split('.')):
        if macros.get(name) != component:
            raise ValueError('runtime numeric APP version differs from its string')
    return version


def verify(build, expected):
    folder = build / 'device_runtime/zephyr'
    header = folder / 'include/generated/zephyr/app_version.h'
    if version_from_header(header) != expected:
        raise ValueError('compiled APP_VERSION_STRING differs from the requested release')
    with (folder / 'zephyr.signed.bin').open('rb') as stream:
        image = stream.read(32)
    if len(image) != 32 or struct.unpack_from('<I', image)[0] != 0x96f3b83d:
        raise ValueError('missing valid MCUboot signed image header')
    major, minor, patch, build_number = struct.unpack_from('<BBHI', image, 20)
    if f'{major}.{minor}.{patch}' != expected or build_number != 0:
        raise ValueError('signed image header version differs from the compiled APP version')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--version', required=True)
    args = parser.parse_args()
    try:
        verify(args.build_dir, args.version)
    except (OSError, ValueError) as error:
        raise SystemExit('[ERR] ' + str(error))
    print('Runtime APP version and signed image header agree: ' + args.version)
