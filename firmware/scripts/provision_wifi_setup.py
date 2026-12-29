#!/usr/bin/env python3
"""Build/install device-bound local HTTPS setup credentials; never flash or reboot.

Uses the existing trusted USB/SSH serial transport. No SSID/password is compiled
into firmware. A separately issued server certificate is mandatory; no insecure
self-signed fallback or reuse of OTA client identity.
"""
import argparse
import datetime
import ipaddress
import json
import os
from pathlib import Path
import secrets
import stat
import struct
import sys
import uuid

from cryptography import x509
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec, padding, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID

from configure_wifi import Connection

RECORD = struct.Struct(
    "!8s37s37s33s33s33s16s16s16sHH1536s1536s"
)
assert RECORD.size == 3305


def private_read(path, maximum=16384):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        info = os.fstat(fd)
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid()
                or stat.S_IMODE(info.st_mode) not in (0o400, 0o600)
                or info.st_nlink != 1 or info.st_size > maximum):
            raise ValueError("Secret must be an owner-only regular file (0400/0600), without links")
        with os.fdopen(fd, "rb", closefd=False) as stream:
            return stream.read(maximum + 1)
    finally:
        os.close(fd)


def canonical_uuid(value):
    if str(uuid.UUID(value)) != value:
        raise ValueError("UUID must be canonical lowercase")
    return value.encode("ascii")


def network_values(address, network, pool):
    ip = ipaddress.IPv4Address(address)
    subnet = ipaddress.IPv4Network(network, strict=True)
    start = ipaddress.IPv4Address(pool)
    private = any(ip in ipaddress.IPv4Network(cidr) for cidr in
                  ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))
    if not private or not 16 <= subnet.prefixlen <= 29:
        raise ValueError("Setup requires an RFC1918 /16 through /29 subnet")
    if (ip not in subnet or start not in subnet or ip == subnet.network_address
            or ip == subnet.broadcast_address or start == subnet.network_address
            or int(start) + 2 > int(subnet.broadcast_address)
            or int(start) <= int(ip) < int(start) + 2):
        raise ValueError("AP address and two-address DHCP pool must be distinct usable hosts")
    return ip, subnet, start


def validate_identity(cert_pem, key_pem, ca_pem, address):
    cert = x509.load_pem_x509_certificate(cert_pem)
    ca = x509.load_pem_x509_certificate(ca_pem)
    key = serialization.load_pem_private_key(key_pem, password=None)
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != 2048:
        raise ValueError("This resource-validated profile requires a dedicated RSA-2048 server key")
    public = lambda key: key.public_bytes(serialization.Encoding.DER,
                                         serialization.PublicFormat.SubjectPublicKeyInfo)
    if public(key.public_key()) != public(cert.public_key()):
        raise ValueError("Server certificate/private key mismatch")
    now = datetime.datetime.now(datetime.timezone.utc)
    for certificate in (cert, ca):
        if not certificate.not_valid_before_utc <= now < certificate.not_valid_after_utc:
            raise ValueError("Certificate is expired or not yet valid")
    if not ca.extensions.get_extension_for_class(x509.BasicConstraints).value.ca:
        raise ValueError("Trust issuer must be a CA")
    if not ca.extensions.get_extension_for_class(x509.KeyUsage).value.key_cert_sign:
        raise ValueError("Issuer must permit certificate signing")
    if cert.extensions.get_extension_for_class(x509.BasicConstraints).value.ca:
        raise ValueError("The server certificate must not be a CA")
    if not cert.extensions.get_extension_for_class(x509.KeyUsage).value.digital_signature:
        raise ValueError("Server certificate must permit digital signatures")
    if cert.signature_hash_algorithm.name not in ("sha256", "sha384", "sha512"):
        raise ValueError("Weak certificate signature algorithm")
    usage = cert.extensions.get_extension_for_class(x509.ExtendedKeyUsage).value
    if ExtendedKeyUsageOID.SERVER_AUTH not in usage:
        raise ValueError("serverAuth EKU is required")
    if ExtendedKeyUsageOID.CLIENT_AUTH in usage:
        raise ValueError("Use a dedicated server identity, not the OTA client certificate")
    if address not in cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value.get_values_for_type(x509.IPAddress):
        raise ValueError("Server certificate must contain the exact AP IPv4 SAN")
    if cert.issuer != ca.subject:
        raise ValueError("Provide the direct issuing CA; intermediate chains are not supported by this bundle")
    issuer = ca.public_key()
    if isinstance(issuer, rsa.RSAPublicKey):
        if issuer.key_size < 2048:
            raise ValueError("Issuer RSA key is too small")
        issuer.verify(cert.signature, cert.tbs_certificate_bytes,
                      cert.signature_algorithm_parameters or padding.PKCS1v15(),
                      cert.signature_hash_algorithm)
    elif isinstance(issuer, ec.EllipticCurvePublicKey):
        if issuer.key_size < 256:
            raise ValueError("Issuer EC key is too small")
        issuer.verify(cert.signature, cert.tbs_certificate_bytes,
                      ec.ECDSA(cert.signature_hash_algorithm))
    else:
        raise ValueError("Unsupported CA key type")
    cert_der = cert.public_bytes(serialization.Encoding.DER)
    key_der = key.private_bytes(serialization.Encoding.DER,
                               serialization.PrivateFormat.TraditionalOpenSSL,
                               serialization.NoEncryption())
    if len(cert_der) > 1536 or len(key_der) > 1536:
        raise ValueError("Server credential exceeds device storage budget")
    return cert_der, key_der


def validate_ap_password(value):
    # Keep the existing 33-byte record ABI; the final byte is the NUL terminator.
    if not 8 <= len(value) <= 32 or any(c < 32 or c > 126 for c in value):
        raise ValueError("AP password must be 8–32 printable ASCII bytes")
    return value.decode("ascii")


def build_bundle(args):
    tenant, executor = canonical_uuid(args.tenant), canonical_uuid(args.executor)
    address, network, pool = network_values(args.address, args.network, args.pool)
    ssid = args.ap_ssid or f"OTAFleet-{args.executor[:8]}"
    if not 1 <= len(ssid) <= 32 or any(ord(c) < 32 or ord(c) > 126 for c in ssid):
        raise ValueError("AP SSID must be 1–32 printable ASCII characters")
    cert, key = validate_identity(Path(args.certificate).read_bytes(),
                                 private_read(args.private_key), Path(args.ca).read_bytes(), address)
    password_file = getattr(args, "ap_password_file", None)
    password = (validate_ap_password(private_read(password_file, 34).removesuffix(b"\r\n").removesuffix(b"\n"))
                if password_file else secrets.token_hex(16))
    # PIN is random per issuance, never a shared firmware/default credential.
    # Device enforcement retains physical activation, 180s and 12 connections.
    code = f"{secrets.randbelow(1_000_000):06d}"
    bundle = RECORD.pack(b"EFAP0001", tenant, executor, ssid.encode(), password.encode(),
                         code.encode(), str(address).encode(), str(network.netmask).encode(),
                         str(pool).encode(), len(cert), len(key), cert, key)
    destination = Path(args.output_directory)
    destination.mkdir(mode=0o700, parents=False, exist_ok=False)
    card = {"ap_ssid": ssid, "ap_password": password, "url": f"https://{address}/",
            "setup_code": code, "steps": [
                "Khi board đang chạy: giữ BOOT 3 giây rồi thả; không nhấn RESET.",
                "Kết nối Wi-Fi ở trên, giữ kết nối dù báo không có Internet, rồi mở URL.",
                "Nhập PIN 6 số ở setup_code và Wi-Fi mới, chọn Save and test connection. Cảnh báo chứng chỉ: nhờ quản trị viên cài CA, không bỏ qua."]}
    manifest = {"schema": "dmi.otafleet.wifi-setup-card.v2", "tenant_id": args.tenant,
                "executor_id": args.executor, "custom_ap_password": bool(password_file),
                "requires_printable_password_firmware": bool(password_file),
                "requires_six_digit_pin_firmware": True}
    for name, data in (("setup.bin", bundle),
                       ("setup-card.json", json.dumps(card, ensure_ascii=False, indent=2).encode() + b"\n"),
                       ("setup-manifest.json", json.dumps(manifest, indent=2).encode() + b"\n")):
        fd = os.open(destination / name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
        with os.fdopen(fd, "wb") as stream:
            stream.write(data)
    print(json.dumps({"created": str(destination), "secrets_printed": False, "device_modified": False}))


def install_bundle(args):
    data = private_read(args.bundle, RECORD.size)
    if len(data) != RECORD.size:
        raise ValueError("Invalid setup bundle size")
    fields = RECORD.unpack(data)
    if (fields[0] != b"EFAP0001" or fields[1].rstrip(b"\0") != canonical_uuid(args.tenant)
            or fields[2].rstrip(b"\0") != canonical_uuid(args.executor)):
        raise ValueError("Bundle does not match the explicit tenant/executor target")
    session = secrets.token_bytes(16)
    connection = Connection(args.port, args.ssh,
                            preserve_control_lines=getattr(args, "preserve_control_lines", False))
    try:
        # Establish RX readiness on this same open USB/SSH connection before
        # sending any secret-bearing writes. Reads retry safely; writes do not.
        connection.request(0, {})
        for offset in range(0, len(data), 192):
            chunk = data[offset:offset + 192]
            result = connection.request(2, {"session": session, "offset": offset, "data": chunk}, command_id=1)
            if result.get("next_offset") != offset + len(chunk):
                raise RuntimeError("Unexpected upload offset; stop without assuming installation")
    finally:
        connection.close()
    print(json.dumps({"installed": True, "executor_id": args.executor,
                      "firmware_flashed": False, "host_rebooted": False,
                      "physical_button_required": True}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    build = commands.add_parser("build")
    install = commands.add_parser("install")
    for command in (build, install):
        command.add_argument("--tenant", required=True)
        command.add_argument("--executor", required=True)
    for option in ("address", "network", "pool", "certificate", "private-key", "ca", "output-directory"):
        build.add_argument(f"--{option}", required=True)
    build.add_argument("--ap-ssid")
    build.add_argument("--ap-password-file", help="Owner-only file: 8–32 printable ASCII bytes, optional final LF/CRLF; omitted = random per-device password")
    install.add_argument("--bundle", required=True)
    install.add_argument("--port", required=True)
    install.add_argument("--ssh")
    install.add_argument("--preserve-control-lines", action="store_true",
                         help="Local POSIX serial: no DTR/RTS changes, keep HUPCL off")
    args = parser.parse_args()
    try:
        (build_bundle if args.command == "build" else install_bundle)(args)
    except Exception as error:
        # Certificate parsers/transport errors may carry private input. Never echo it.
        print(f"Setup operation failed ({type(error).__name__}); no success claimed. Check protected inputs, target binding, certificate and serial transport.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
