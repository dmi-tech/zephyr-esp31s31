#!/usr/bin/env python3
"""Fail closed when a provisioning trust anchor cannot authenticate its endpoint.

The TCP target may be a controlled DNS override or tunnel, but TLS always uses
the declared DNS hostname for SNI and hostname verification.  Routing can
therefore never bypass endpoint identity validation.
"""

from __future__ import annotations

import argparse
import ipaddress
import re
import socket
import ssl
import sys
from pathlib import Path


HOST = re.compile(r"^(?=.{1,253}$)(?=.*[a-z])[a-z0-9](?:[a-z0-9.-]*[a-z0-9])?$")


class EndpointTrustError(ValueError):
    """A caller supplied endpoint or trust input is unsafe."""


def dns_name(value: str, label: str) -> str:
    if not HOST.fullmatch(value):
        raise EndpointTrustError(f"{label} must be a lowercase DNS hostname")
    return value


def connect_target(value: str) -> str:
    try:
        return str(ipaddress.ip_address(value))
    except ValueError:
        return dns_name(value, "connect host")


def regular_file(path: Path, label: str) -> Path:
    try:
        resolved = path.resolve(strict=True)
    except OSError as error:
        raise EndpointTrustError(f"{label} is unreadable") from error
    if not resolved.is_file() or resolved.stat().st_size < 64:
        raise EndpointTrustError(f"{label} must be a nonempty regular file")
    return resolved


def verify(
    *,
    server_host: str,
    connect_host: str,
    port: int,
    ca_file: Path,
    timeout_seconds: float,
    client_certificate: Path | None = None,
    client_key: Path | None = None,
) -> None:
    """Complete a hostname-checked TLS handshake with an explicit CA bundle."""
    if not 1 <= port <= 65535:
        raise EndpointTrustError("port must be between 1 and 65535")
    if not 0.1 <= timeout_seconds <= 30:
        raise EndpointTrustError("timeout seconds must be between 0.1 and 30")
    if (client_certificate is None) != (client_key is None):
        raise EndpointTrustError("client certificate and key must be supplied together")

    # Do not use create_default_context(): an OS-installed private root could
    # mask a wrong selected CA at this factory trust boundary.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.check_hostname = True
    # A DNS identity must be present in subjectAltName.  Common Name fallback
    # is legacy behaviour and makes certificate issuance policy ambiguous.
    context.hostname_checks_common_name = False
    context.verify_mode = ssl.CERT_REQUIRED
    context.load_verify_locations(cafile=str(ca_file))
    if client_certificate is not None and client_key is not None:
        context.load_cert_chain(certfile=str(client_certificate), keyfile=str(client_key))

    try:
        with socket.create_connection((connect_host, port), timeout=timeout_seconds) as raw:
            with context.wrap_socket(raw, server_hostname=server_host):
                return
    except (OSError, ssl.SSLError) as error:
        raise EndpointTrustError(
            "TLS handshake did not validate the configured CA and hostname"
        ) from error


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True, help="TLS SNI and expected DNS hostname")
    parser.add_argument("--ca-file", type=Path, required=True)
    parser.add_argument("--port", type=int, default=443)
    parser.add_argument("--timeout-seconds", type=float, default=10)
    parser.add_argument(
        "--connect-host",
        help="optional TCP target; TLS still validates --host, never this value",
    )
    parser.add_argument("--client-certificate", type=Path)
    parser.add_argument("--client-key", type=Path)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        host = dns_name(args.host, "host")
        target = connect_target(args.connect_host) if args.connect_host else host
        ca_file = regular_file(args.ca_file, "CA file")
        certificate = (
            regular_file(args.client_certificate, "client certificate")
            if args.client_certificate is not None
            else None
        )
        key = (
            regular_file(args.client_key, "client key")
            if args.client_key is not None
            else None
        )
        verify(
            server_host=host,
            connect_host=target,
            port=args.port,
            ca_file=ca_file,
            timeout_seconds=args.timeout_seconds,
            client_certificate=certificate,
            client_key=key,
        )
    except (EndpointTrustError, OSError, ssl.SSLError):
        print(
            "Endpoint TLS preflight failed; no firmware was flashed. "
            "Review the selected site, endpoint CA, and device identity.",
            file=sys.stderr,
        )
        return 1
    print(f"endpoint_tls_verified={host}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
