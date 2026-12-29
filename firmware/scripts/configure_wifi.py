#!/usr/bin/env python3
"""Configure running OTA firmware via local serial or SSH Gateway serial.

Requires pyserial and cbor2 (already in the pinned Zephyr workspace venv).
No flash operation, private keys, firmware rebuild, or infrastructure deployment.
"""
import argparse
import base64
import binascii
import getpass
import io
import ipaddress
import json
import os
import select
import shlex
import stat
import struct
import subprocess
import sys
import time

import cbor2
import serial

GROUP = 80
HEADER = struct.Struct("!BBHHBB")
PHASES = {0: "stable", 1: "staged", 2: "trying", 3: "reverted"}
MAX_PACKET = 1024

# Uses only Python's standard library on the Gateway. Password travels inside
# SSH stdin, never in argv, logs, remote files or shell history. No DTR/RTS reset.
SERIAL_BRIDGE = r'''
import fcntl, os, select, sys, termios, tty
fd = os.open(sys.argv[1], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
previous = termios.tcgetattr(fd)
try:
    # TCSAFLUSH (setraw's default) drains USB output before applying settings;
    # a stalled endpoint can block there before the bounded SMP exchange starts.
    tty.setraw(fd, termios.TCSANOW)
    attrs = termios.tcgetattr(fd)
    attrs[4] = attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    while True:
        ready, _, _ = select.select([fd, 0], [], [], 30)
        if not ready:
            break
        for source in ready:
            data = os.read(source, 4096)
            if not data:
                sys.exit(0)
            destination = 1 if source == fd else fd
            while data:
                _, writable, _ = select.select([], [destination], [], 5)
                if not writable:
                    raise TimeoutError("serial bridge write timeout")
                count = os.write(destination, data)
                data = data[count:]
finally:
    termios.tcsetattr(fd, termios.TCSANOW, previous)
    os.close(fd)
'''

# Explicit recovery only; never reset a USB bus or the Gateway. Identity must
# match the operator's expected serial immediately before the device ioctl.
USB_RECOVERY = r'''
import fcntl, json, os, stat, sys
from pathlib import Path
port = Path(sys.argv[1]).resolve(strict=True)
expected = sys.argv[2]
if not expected or not stat.S_ISCHR(port.stat().st_mode):
    raise ValueError("An explicit character device and expected serial are required")
device = (Path('/sys/class/tty') / port.name / 'device').resolve(strict=True)
usb = next((p for p in (device, *device.parents)
            if (p / 'busnum').is_file() and (p / 'devnum').is_file()), None)
if usb is None or (usb / 'bDeviceClass').read_text().strip() == '09':
    raise ValueError("Target is not a leaf USB serial device")
if (usb / 'serial').read_text().strip() != expected:
    raise ValueError("USB serial identity mismatch; reset refused")
bus = int((usb / 'busnum').read_text())
number = int((usb / 'devnum').read_text())
node = f'/dev/bus/usb/{bus:03d}/{number:03d}'
fd = os.open(node, os.O_WRONLY)
try:
    if (usb / 'serial').read_text().strip() != expected:
        raise ValueError("USB identity changed; reset refused")
    fcntl.ioctl(fd, 0x5514, 0)  # Linux USBDEVFS_RESET, this device only.
finally:
    os.close(fd)
print(json.dumps({'usb_serial': expected, 'connection_reset': True,
                  'host_rebooted': False, 'firmware_written': False}))
'''


def recover_usb(args):
    argv = ["python3", "-c", USB_RECOVERY, args.port, args.expect_serial]
    if args.ssh:
        if args.ssh.startswith("-"):
            raise ValueError("Invalid SSH host")
        argv = ["ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=8",
                args.ssh, shlex.join(argv)]
    try:
        result = subprocess.run(argv, capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired as error:
        raise TimeoutError("USB recovery timed out; inspect the selected connection") from error
    if result.returncode != 0:
        raise RuntimeError("USB reset refused/failed; verify serial identity, permissions and port")
    print(result.stdout.strip())
    return 0


def frames(packet):
    if len(packet) + 2 > MAX_PACKET:
        raise ValueError("SMP packet exceeds the provisioning limit")
    raw = struct.pack("!H", len(packet) + 2) + packet
    raw += struct.pack("!H", binascii.crc_hqx(packet, 0))
    return [
        (b"\x06\x09" if index == 0 else b"\x04\x14")
        + base64.b64encode(raw[index:index + 93]) + b"\n"
        for index in range(0, len(raw), 93)
    ]


class Decoder:
    def __init__(self):
        self.raw = bytearray()
        self.expected = None

    def feed(self, line):
        # Console messages may precede the SMP marker on the same line.
        start = line.find(b"\x06\x09")
        continuation = line.find(b"\x04\x14")
        if start >= 0:
            self.raw.clear()
            self.expected = None
            encoded = line[start + 2:].strip()
        elif continuation >= 0 and self.expected is not None:
            encoded = line[continuation + 2:].strip()
        else:
            return None
        try:
            self.raw.extend(base64.b64decode(encoded, validate=True))
        except binascii.Error as error:
            raise ValueError("Malformed SMP frame") from error
        if self.expected is None:
            if len(self.raw) < 2:
                raise ValueError("Missing SMP serial length")
            self.expected = struct.unpack("!H", self.raw[:2])[0]
            del self.raw[:2]
            if not HEADER.size + 2 <= self.expected <= MAX_PACKET:
                raise ValueError("Invalid SMP serial length")
        if len(self.raw) > self.expected:
            raise ValueError("SMP response exceeds declared length")
        if len(self.raw) == self.expected:
            if binascii.crc_hqx(self.raw, 0) != 0:
                raise ValueError("SMP response CRC mismatch")
            return bytes(self.raw[:-2])
        return None


def decode_response(packet, operation, sequence, command_id=0):
    if len(packet) < HEADER.size:
        raise ValueError("Truncated SMP response")
    op, flags, length, group, seq, command = HEADER.unpack(packet[:HEADER.size])
    if (op, flags, group, seq, command) != (operation + 1, 0, GROUP, sequence, command_id):
        raise ValueError("SMP response does not match the request")
    if length != len(packet) - HEADER.size:
        raise ValueError("SMP payload length mismatch")
    stream = io.BytesIO(packet[HEADER.size:])
    result = cbor2.CBORDecoder(stream).decode()
    if stream.read(1) or not isinstance(result, dict):
        raise ValueError("Invalid SMP response body")
    if result.get("rc", 0) or result.get("err"):
        # Do not include response data: it might be from untrusted firmware.
        raise RuntimeError("Firmware rejected the management request or lacks Wi-Fi configuration")
    code = result.get("result")
    if type(code) is not int:
        raise ValueError("Missing or invalid configuration result code")
    if code != 0:
        raise RuntimeError(f"Wi-Fi configuration rejected (code {code})")
    return result


class Connection:
    def __init__(self, port, ssh_host=None, preserve_control_lines=False):
        self.process = None
        self.serial = None
        self._raw_fd = None
        if preserve_control_lines:
            if ssh_host or os.name != "posix":
                raise ValueError("--preserve-control-lines requires a local POSIX serial port")
            self._open_preserved_serial(port)
        elif ssh_host:
            if ssh_host.startswith("-"):
                raise ValueError("Invalid SSH host")
            command = shlex.join(["python3", "-c", SERIAL_BRIDGE, port])
            self.process = subprocess.Popen(
                ["ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=8", ssh_host, command],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL, bufsize=0,
            )
            self.reader = self.process.stdout
            self.writer = self.process.stdin
        else:
            self.serial = serial.Serial()
            self.serial.port = port
            self.serial.baudrate = 115200
            self.serial.timeout = 0.2
            self.serial.write_timeout = 5
            self.serial.exclusive = True
            self.serial.dtr = False
            self.serial.rts = False
            self.serial.open()
            self.reader = self.writer = self.serial
        # Native USB may enumerate before application RX is initialized. Keep
        # this connection open and consume startup output before its first read.
        self._settle_until = time.monotonic() + 5

    def _open_preserved_serial(self, port):
        import fcntl
        import termios
        import tty
        fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            if not stat.S_ISCHR(os.fstat(fd).st_mode):
                raise ValueError("Preserved serial transport requires a character device")
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            previous = termios.tcgetattr(fd)
            # Deliberately retain HUPCL off on close: restoring it would itself
            # request a modem-line hangup on the connection we must preserve.
            previous[2] &= ~termios.HUPCL
            termios.tcsetattr(fd, termios.TCSANOW, previous)
            tty.setraw(fd, termios.TCSANOW)
            attributes = termios.tcgetattr(fd)
            attributes[4] = attributes[5] = termios.B115200
            termios.tcsetattr(fd, termios.TCSANOW, attributes)
            self.reader = self.writer = os.fdopen(fd, "r+b", buffering=0)
            self._raw_previous = previous
            self._raw_fd = fd
        except BaseException:
            os.close(fd)
            raise

    def close(self):
        if getattr(self, "_raw_fd", None) is not None:
            import termios
            try:
                termios.tcsetattr(self._raw_fd, termios.TCSANOW, self._raw_previous)
            finally:
                self.reader.close()
                self._raw_fd = None
        if self.serial:
            self.serial.close()
        if self.process:
            self.process.stdin.close()
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.process.terminate()
                self.process.wait(timeout=2)
            self.process.stdout.close()

    def _settle_read_transport(self, deadline):
        settle_until = min(getattr(self, "_settle_until", 0), deadline)
        while (now := time.monotonic()) < settle_until:
            available, _, _ = select.select([self.reader], [], [], min(0.2, settle_until - now))
            if available:
                # Do not persist or display console output: it is untrusted and
                # can contain private provisioning diagnostics from old builds.
                if not os.read(self.reader.fileno(), 4096):
                    raise ConnectionError("Serial/SSH disconnected during startup readiness")
        self._settle_until = 0

    def _send_frames(self, request_frames, deadline):
        for frame in request_frames:
            if getattr(self, "_raw_fd", None) is not None:
                pending = memoryview(frame)
                while pending:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0:
                        raise TimeoutError("SMP send deadline expired; do not assume the change was applied")
                    try:
                        _, writable, _ = select.select([], [self._raw_fd], [], remaining)
                        if not writable or time.monotonic() >= deadline:
                            raise TimeoutError("SMP write timeout; do not assume the change was applied")
                        written = os.write(self._raw_fd, pending)
                    except (BlockingIOError, InterruptedError):
                        continue
                    if written <= 0:
                        raise ConnectionError("Serial disconnected during SMP write")
                    pending = pending[written:]
                continue
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("SMP send deadline expired; do not assume the change was applied")
            device = getattr(self, "serial", None)
            previous_timeout = device.write_timeout if device is not None else None
            if device is not None:
                device.write_timeout = min(remaining, previous_timeout or 5)
            try:
                written = self.writer.write(frame)
            finally:
                if device is not None:
                    device.write_timeout = previous_timeout
            if written != len(frame):
                raise TimeoutError("Incomplete SMP write; do not assume the change was applied")
            # Serial.write and the bufsize=0 SSH pipe are already unbuffered.
            # Serial.flush calls tcdrain, which ignores write_timeout and can
            # block indefinitely when a native USB endpoint is still starting.

    def request(self, operation, payload, command_id=0):
        sequence = int.from_bytes(os.urandom(1), "big")
        body = cbor2.dumps(payload)
        packet = HEADER.pack(operation, 0, len(body), GROUP, sequence, command_id) + body
        request_frames = frames(packet)
        started = time.monotonic()
        # Opening native USB may precede firmware RX readiness. Only identical
        # read requests can be repeated; a timed-out mutation is always unknown.
        deadline = started + (30 if operation == 0 else 10)
        if operation == 0 and getattr(self, "_settle_until", 0) > 0:
            self._settle_read_transport(deadline)
        self._send_frames(request_frames, deadline)
        next_read_retry = time.monotonic() + 5
        decoder = Decoder()
        line = bytearray()
        while (now := time.monotonic()) < deadline:
            if operation == 0 and now >= next_read_retry:
                self._send_frames(request_frames, deadline)
                next_read_retry = now + 5
                # Account for time spent writing without restarting the budget.
                continue
            available, _, _ = select.select([self.reader], [], [], min(0.2, deadline - now))
            if not available:
                continue
            byte = os.read(self.reader.fileno(), 1)
            if not byte:
                raise ConnectionError("Serial/SSH disconnected; check device and SSH access")
            line += byte
            if len(line) > 4096:
                raise ValueError("Overlong serial response")
            if byte == b"\n":
                response = decoder.feed(bytes(line))
                line.clear()
                if response is not None:
                    # A repeated read can leave one more identical read reply
                    # queued. It must not be mistaken for a later mutation ACK.
                    if (response == getattr(self, "_completed_read_reply", None)
                            and HEADER.unpack(response[:HEADER.size]) !=
                            (operation + 1, 0, len(response) - HEADER.size,
                             GROUP, sequence, command_id)):
                        continue
                    result = decode_response(response, operation, sequence, command_id)
                    if operation == 0:
                        self._completed_read_reply = response
                    return result
        raise TimeoutError("No matching SMP response; do not assume the change was applied")


def request(args, operation, payload):
    connection = Connection(args.port, args.ssh,
                            preserve_control_lines=getattr(args, "preserve_control_lines", False))
    try:
        return connection.request(operation, payload)
    finally:
        connection.close()


def read_psk(path):
    if path is None:
        secret = getpass.getpass("Wi-Fi password (not echoed): ").encode("utf-8")
    else:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(fd, "rb") as file:
            info = os.fstat(file.fileno())
            if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid()
                    or stat.S_IMODE(info.st_mode) not in (0o400, 0o600)):
                raise ValueError("PSK file must be owned by you and have mode 0400 or 0600")
            secret = file.read(65)
        # One conventional line ending; preserve meaningful leading/trailing spaces.
        secret = secret.removesuffix(b"\n").removesuffix(b"\r")
    if not 8 <= len(secret) <= 63 or any(byte < 32 or byte > 126 for byte in secret):
        raise ValueError("WPA2 passphrase must contain 8–63 printable ASCII bytes")
    return secret


def show_status(result):
    allowed = {key: result[key] for key in
               ("schema", "revision", "ssid", "dns", "dns_fallback", "trial_seconds")
               if key in result}
    # Optional numeric device diagnostics; never echo arbitrary response fields.
    for key in ("sync_stage", "sync_result", "sync_http_status", "sync_elapsed_ms",
                "sync_attempts", "sync_successes"):
        if type(result.get(key)) is int:
            allowed[key] = result[key]
    allowed["phase"] = PHASES.get(result.get("phase"), "unknown")
    print(json.dumps(allowed, ensure_ascii=True, indent=2), flush=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="Explicit serial device/by-id path")
    parser.add_argument("--ssh", help="Trusted Gateway SSH target; needs python3 and serial access")
    parser.add_argument("--preserve-control-lines", action="store_true",
                        help="Local POSIX: avoid DTR/RTS changes and keep HUPCL off across close")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("status")
    recovery = commands.add_parser("recover-usb", help="Reset only the selected USB connection")
    recovery.add_argument("--expect-serial", required=True,
                          help="Exact USB serial identity; mismatch refuses the reset")
    change = commands.add_parser("set")
    change.add_argument("--ssid", required=True)
    change.add_argument("--psk-file", help="Owner-only file; otherwise prompt without echo")
    change.add_argument("--dns", default="", help="IPv4 DNS override; omitted means DHCP")
    change.add_argument("--dns-fallback", default="")
    change.add_argument("--wait", type=int, default=240, help="Seconds to await commit/revert")
    args = parser.parse_args(argv)
    if args.command == "recover-usb":
        return recover_usb(args)
    if args.command == "set":
        if not 1 <= len(args.ssid.encode("utf-8")) <= 32 or "\0" in args.ssid:
            parser.error("SSID must be 1–32 UTF-8 bytes with no NUL")
        if not 0 <= args.wait <= 900:
            parser.error("--wait must be between 0 and 900 seconds")
        for address in (args.dns, args.dns_fallback):
            if address:
                ipaddress.IPv4Address(address)
        if args.dns_fallback and not args.dns:
            parser.error("--dns-fallback requires --dns")
    status = request(args, 0, {})
    show_status(status)
    if args.command == "status":
        return 0
    if status.get("schema") != 1 or status.get("phase") not in (0, 3):
        raise RuntimeError("Firmware busy or unsupported configuration schema")
    revision = status["revision"]
    payload = {"revision": revision, "ssid": args.ssid, "psk": read_psk(args.psk_file),
               "dns": args.dns, "dns_fallback": args.dns_fallback}
    try:
        request(args, 2, payload)
    finally:
        payload.pop("psk", None)
    print("Staged. Board applies after OTA is idle; only authenticated HTTPS commits it.", flush=True)
    if args.wait == 0:
        return 0
    deadline = time.monotonic() + args.wait
    while time.monotonic() < deadline:
        time.sleep(3)
        try:
            status = request(args, 0, {})
        except (OSError, TimeoutError, RuntimeError):
            continue  # USB may re-enumerate during the intentional board reboot.
        if status.get("revision") != revision + 1:
            raise RuntimeError("Configuration revision changed unexpectedly; inspect status")
        if status.get("phase") in (0, 3):
            show_status(status)
            return 0 if status["phase"] == 0 else 2
    raise TimeoutError("Still awaiting the result. Run status; do not resend blindly.")


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, TimeoutError) as error:
        print(f"Error: {error}", file=sys.stderr)
        sys.exit(1)
