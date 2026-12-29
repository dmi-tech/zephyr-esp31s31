#!/usr/bin/env python3

"""Send one bounded, signed command to the STM32 recovery listener."""

import argparse
import base64
import json
import socket
import ssl
import time
import uuid
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey


SIGNATURE_CONTEXT = b"dmi.otafleet.recovery-command.v1\x00"


def arguments():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("health", "reboot", "rollback"))
    parser.add_argument("--host", required=True)
    parser.add_argument("--port", type=int, default=9443)
    parser.add_argument("--executor-id", required=True)
    parser.add_argument("--sequence", type=int, required=True)
    parser.add_argument("--client-cert", required=True)
    parser.add_argument("--client-key", required=True)
    parser.add_argument("--server-ca", required=True)
    parser.add_argument("--command-signing-key", required=True)
    parser.add_argument("--timeout", type=float, default=8.0)
    return parser.parse_args()


def load_signing_key(path: str) -> Ed25519PrivateKey:
    key = serialization.load_pem_private_key(Path(path).read_bytes(), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError("recovery command key must be Ed25519")
    return key


def main():
    args = arguments()
    executor_id = str(uuid.UUID(args.executor_id))
    if executor_id != args.executor_id or args.sequence < 1:
        raise ValueError("executor ID must be canonical and sequence must be positive")
    if not 1 <= args.port <= 65535 or not 0.5 <= args.timeout <= 30.0:
        raise ValueError("port or timeout is outside the bounded recovery policy")

    now_ms = int(time.time() * 1000)
    request_id = str(uuid.uuid4())
    signed = (
        f"EFREC1|{args.action}|{executor_id}|{request_id}|{args.sequence}|"
        f"{now_ms}|{now_ms + 60_000}"
    ).encode("ascii")
    signature = load_signing_key(args.command_signing_key).sign(
        SIGNATURE_CONTEXT + signed
    )
    request = signed + b"|" + base64.b64encode(signature) + b"\n"

    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=args.server_ca)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(args.client_cert, args.client_key)
    with socket.create_connection((args.host, args.port), timeout=args.timeout) as raw:
        with context.wrap_socket(raw, server_hostname=args.host) as connection:
            connection.settimeout(args.timeout)
            connection.sendall(request)
            response = b""
            while b"\n" not in response and len(response) < 1024:
                fragment = connection.recv(1024 - len(response))
                if not fragment:
                    break
                response += fragment

    if not response.endswith(b"\n") or len(response) >= 1024:
        raise RuntimeError("bounded recovery response was incomplete")
    decoded = json.loads(response)
    print(json.dumps(decoded, indent=2, sort_keys=True))
    if decoded.get("code", 500) >= 400:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
