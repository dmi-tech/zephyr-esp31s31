#!/usr/bin/env python3

import argparse
import re
import sys
import time

import serial


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", required=True)
    parser.add_argument("--executor", required=True)
    parser.add_argument("--nonce", required=True)
    parser.add_argument("--timeout", type=int, default=90)
    return parser.parse_args()


def main():
    args = parse_args()
    if not re.fullmatch(r"[0-9a-f]{16}", args.nonce) or args.timeout < 1:
        raise ValueError("invalid provisioning nonce or timeout")
    port = args.port
    expected = (
        f"OTAFLEET_PROVISIONING_COMPLETE executor={args.executor} nonce={args.nonce}"
    )
    deadline = time.monotonic() + args.timeout
    while time.monotonic() < deadline:
        try:
            # Native USB disappears during reset and can re-enumerate after
            # esptool exits. Reconnect within the original deadline; never
            # treat opening the port as evidence that enrollment completed.
            with serial.Serial(port, 115200, timeout=1) as stream:
                while time.monotonic() < deadline:
                    line = stream.readline().decode("utf-8", errors="replace").strip()
                    if not line:
                        continue
                    print(line)
                    if re.search(re.escape(expected) + r"(?![0-9a-f])", line):
                        return 0
                    if (
                        "OTAFLEET_PROVISIONING_FAILED" in line
                        and re.search(r"nonce=" + args.nonce + r"(?![0-9a-f])", line)
                    ):
                        return 1
        except (serial.SerialException, OSError):
            remaining = deadline - time.monotonic()
            if remaining > 0:
                time.sleep(min(0.2, remaining))
    print("factory provisioning completion timed out", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
