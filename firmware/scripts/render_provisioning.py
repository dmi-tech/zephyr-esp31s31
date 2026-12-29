#!/usr/bin/env python3

import argparse
import base64
import binascii
import ipaddress
import json
import os
import re
import struct
import subprocess
from pathlib import Path


UUID = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")
HOST = re.compile(r"^(?=.{1,127}$)(?=.*[a-z])[a-z0-9](?:[a-z0-9.-]*[a-z0-9])$")
TOKEN = re.compile(r"^[a-z][a-z0-9._:-]{0,126}[a-z0-9]$")
KMS_TOKEN = re.compile(
    r"^kms://[A-Za-z0-9.-]+(?:/[A-Za-z0-9._~:-]+)+$"
)
NON_SIGNING_AUTHORITIES = frozenset({"production-quick:mender-import"})


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    parser.add_argument("--marker-output", required=True)
    parser.add_argument("--marker-nonce", required=True)
    parser.add_argument("--control-host", required=True)
    parser.add_argument("--control-relay-host", default="")
    parser.add_argument("--artifact-host", required=True)
    parser.add_argument("--time-host", required=True)
    parser.add_argument(
        "--network-link", choices=("ethernet", "wifi"), default="ethernet"
    )
    parser.add_argument("--network-mode", choices=("dhcp", "static"), default="dhcp")
    parser.add_argument("--wifi-ssid", default="")
    wifi_secret = parser.add_mutually_exclusive_group()
    wifi_secret.add_argument("--wifi-psk", default="")
    wifi_secret.add_argument("--wifi-psk-file")
    parser.add_argument("--dns-override", default="")
    parser.add_argument("--dns-fallback", default="")
    parser.add_argument("--static-ipv4", default="")
    parser.add_argument("--static-netmask", default="")
    parser.add_argument("--static-gateway", default="")
    parser.add_argument("--static-dns", default="")
    parser.add_argument("--tenant-id", required=True)
    parser.add_argument("--executor-id", required=True)
    parser.add_argument("--initial-command-cursor-file")
    parser.add_argument(
        "--server-ca",
        required=True,
        help="CA PEM that validates the control server hostname",
    )
    parser.add_argument(
        "--client-ca",
        required=True,
        help="CA PEM that issued the device TLS client certificate",
    )
    parser.add_argument("--relay-ca", required=True)
    parser.add_argument("--artifact-ca", required=True)
    parser.add_argument("--client-cert", required=True)
    parser.add_argument("--client-key", required=True)
    parser.add_argument("--command-public-key-base64", required=True)
    parser.add_argument("--command-key-name", required=True)
    parser.add_argument("--command-key-version", required=True, type=int)
    parser.add_argument("--tls-ca-tag", type=int, default=4101)
    parser.add_argument("--tls-identity-tag", type=int, default=4102)
    parser.add_argument("--relay-ca-tag", type=int, default=4103)
    parser.add_argument("--artifact-ca-tag", type=int, default=4104)
    parser.add_argument("--enable-network-recovery", action="store_true")
    parser.add_argument("--recovery-port", type=int, default=9443)
    parser.add_argument("--recovery-allowed-cidr", default="")
    parser.add_argument("--recovery-client-ca")
    parser.add_argument("--recovery-server-cert")
    parser.add_argument("--recovery-server-key")
    parser.add_argument("--recovery-ca-tag", type=int, default=4111)
    parser.add_argument("--recovery-identity-tag", type=int, default=4112)
    parser.add_argument("--tls-key-psa-id", type=lambda value: int(value, 0), default=0x0E0A0102)
    parser.add_argument("--command-key-psa-id", type=lambda value: int(value, 0), default=0x0E0A0101)
    return parser.parse_args()


def pem(path: str, marker: bytes) -> bytes:
    value = Path(path).read_bytes()
    if len(value) < 64 or len(value) > 4095 or marker not in value or b"\x00" in value:
        raise ValueError(f"invalid PEM input: {path}")
    if not value.endswith(b"\n"):
        value += b"\n"
    return value + b"\x00"


def c_array(name: str, value: bytes) -> str:
    rows = []
    for offset in range(0, len(value), 12):
        rows.append("\t" + ", ".join(f"0x{byte:02x}" for byte in value[offset : offset + 12]))
    return f"static const unsigned char {name}[] = {{\n" + ",\n".join(rows) + "\n};\n"


def c_hex_string(value: bytes) -> str:
    """Render arbitrary bytes as concatenated C literals without escaping ambiguity."""
    return "".join(f'"\\x{byte:02x}"' for byte in value) or '""'


def der_value(data: bytes, offset: int, expected_tag: int) -> tuple[bytes, int]:
    if offset >= len(data) or data[offset] != expected_tag:
        raise ValueError("unexpected private-key DER structure")
    offset += 1
    if offset >= len(data):
        raise ValueError("truncated private-key DER length")
    length = data[offset]
    offset += 1
    if length & 0x80:
        octets = length & 0x7F
        if octets == 0 or octets > 4 or offset + octets > len(data):
            raise ValueError("invalid private-key DER length")
        length = int.from_bytes(data[offset : offset + octets], "big")
        offset += octets
    end = offset + length
    if end > len(data):
        raise ValueError("truncated private-key DER value")
    return data[offset:end], end


def p256_private_scalar(key_path: str, certificate_path: str) -> bytes:
    try:
        private_der = subprocess.run(
            ["openssl", "pkey", "-in", key_path, "-outform", "DER"],
            check=True,
            capture_output=True,
        ).stdout
        key_public = subprocess.run(
            ["openssl", "pkey", "-in", key_path, "-pubout", "-outform", "DER"],
            check=True,
            capture_output=True,
        ).stdout
        certificate_public_pem = subprocess.run(
            ["openssl", "x509", "-in", certificate_path, "-pubkey", "-noout"],
            check=True,
            capture_output=True,
        ).stdout
        certificate_public = subprocess.run(
            ["openssl", "pkey", "-pubin", "-outform", "DER"],
            input=certificate_public_pem,
            check=True,
            capture_output=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError) as error:
        raise ValueError("client identity must contain a readable EC private key and certificate") from error
    if key_public != certificate_public:
        raise ValueError("client certificate does not match its private key")
    # id-ecPublicKey followed by prime256v1 in SubjectPublicKeyInfo.
    if bytes.fromhex("06082a8648ce3d030107") not in key_public:
        raise ValueError("client private key must use the P-256 curve")
    sequence, end = der_value(private_der, 0, 0x30)
    if end != len(private_der):
        raise ValueError("private-key DER contains trailing data")
    _, offset = der_value(sequence, 0, 0x02)
    scalar, _ = der_value(sequence, offset, 0x04)
    if len(scalar) != 32:
        raise ValueError("P-256 private key must contain a 32-byte scalar")
    return scalar


def validate_client_certificate_contract(
    certificate_path: str, ca_path: str, tenant_id: str, executor_id: str
) -> None:
    expected = (
        f"spiffe://otafleet/tenant/{tenant_id}/ota-executor/{executor_id}"
    )
    try:
        verification = subprocess.run(
            [
                "openssl", "verify", "-purpose", "sslclient",
                "-CAfile", ca_path, certificate_path,
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        extension = subprocess.run(
            [
                "openssl", "x509", "-in", certificate_path,
                "-noout", "-ext", "subjectAltName",
            ],
            check=True,
            capture_output=True,
            text=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError) as error:
        raise ValueError("client certificate contract is unreadable") from error
    if verification.returncode != 0:
        raise ValueError("client certificate is not a valid TLS client under the control CA")
    uris = re.findall(r"URI:([^,\s]+)", extension)
    if uris != [expected]:
        raise ValueError("client certificate must contain the exact OTAFleet executor SPIFFE URI as its only URI SAN")


def main():
    args = parse_args()
    if not all(
        HOST.fullmatch(host)
        for host in (args.control_host, args.artifact_host, args.time_host)
    ):
        raise ValueError("control, artifact and time endpoints must be DNS hostnames")
    if args.control_relay_host and not HOST.fullmatch(args.control_relay_host):
        raise ValueError("control relay must be a DNS hostname, not a URL")
    static_values = (
        args.static_ipv4,
        args.static_netmask,
        args.static_gateway,
        args.static_dns,
    )
    if args.dns_override:
        dns_override = ipaddress.IPv4Address(args.dns_override)
        if (
            dns_override.is_loopback
            or dns_override.is_multicast
            or dns_override.is_unspecified
        ):
            raise ValueError("invalid DNS override")
    if args.dns_fallback:
        dns_fallback = ipaddress.IPv4Address(args.dns_fallback)
        if not args.dns_override:
            raise ValueError("DNS fallback requires a primary override")
        if dns_fallback == dns_override:
            raise ValueError("DNS fallback must differ from the primary override")
        if (
            dns_fallback.is_loopback
            or dns_fallback.is_multicast
            or dns_fallback.is_unspecified
        ):
            raise ValueError("invalid DNS fallback")
    if args.network_mode == "dhcp" and any(static_values):
        raise ValueError("DHCP provisioning must not contain static IPv4 values")
    if args.network_mode == "static":
        if not all(static_values):
            raise ValueError("static provisioning requires address, netmask, gateway and DNS")
        interface = ipaddress.IPv4Interface(f"{args.static_ipv4}/{args.static_netmask}")
        gateway = ipaddress.IPv4Address(args.static_gateway)
        dns = ipaddress.IPv4Address(args.static_dns)
        if (
            interface.ip in (interface.network.network_address, interface.network.broadcast_address)
            or gateway not in interface.network
            or gateway in (interface.network.network_address, interface.network.broadcast_address)
            or interface.ip.is_loopback
            or interface.ip.is_multicast
            or interface.ip.is_unspecified
            or dns.is_loopback
            or dns.is_multicast
            or dns.is_unspecified
        ):
            raise ValueError("invalid static IPv4 provisioning profile")
    ssid = args.wifi_ssid.encode("utf-8")
    if args.wifi_psk_file:
        psk_path = Path(args.wifi_psk_file)
        if not psk_path.is_file() or psk_path.stat().st_mode & 0o077:
            raise ValueError("Wi-Fi PSK file must be a regular owner-only file")
        psk = psk_path.read_bytes()
    else:
        psk = args.wifi_psk.encode("utf-8")
    if args.network_link == "wifi":
        if args.network_mode != "dhcp":
            raise ValueError("Wi-Fi provisioning requires DHCP")
        if not 1 <= len(ssid) <= 32 or b"\x00" in ssid:
            raise ValueError("Wi-Fi SSID must contain 1 to 32 UTF-8 bytes")
        if not 8 <= len(psk) <= 63 or any(
            byte < 0x20 or byte > 0x7E for byte in psk
        ):
            raise ValueError("Wi-Fi PSK must contain 8 to 63 printable ASCII bytes")
    elif ssid or psk:
        raise ValueError("Wi-Fi credentials require --network-link wifi")
    if not UUID.fullmatch(args.tenant_id) or not UUID.fullmatch(args.executor_id):
        raise ValueError("tenant and executor identities must be canonical UUIDs")
    if args.command_key_name in NON_SIGNING_AUTHORITIES or not (
        TOKEN.fullmatch(args.command_key_name)
        or KMS_TOKEN.fullmatch(args.command_key_name)
    ) or args.command_key_version < 1:
        raise ValueError("invalid command trust key identity")
    if not all(1 <= tag <= 0x7FFFFFFF for tag in (
        args.tls_ca_tag, args.tls_identity_tag, args.relay_ca_tag,
        args.artifact_ca_tag
    )):
        raise ValueError("TLS tags must be positive int32 values")
    if len({args.tls_ca_tag, args.tls_identity_tag, args.relay_ca_tag,
            args.artifact_ca_tag}) != 4:
        raise ValueError("control, identity, relay and artifact TLS tags must be distinct")
    recovery_inputs = (
        args.recovery_client_ca,
        args.recovery_server_cert,
        args.recovery_server_key,
    )
    if args.enable_network_recovery:
        if not all(recovery_inputs) or not args.recovery_allowed_cidr:
            raise ValueError(
                "network recovery requires client CA, server certificate/key and allowed CIDR"
            )
        network = ipaddress.IPv4Network(args.recovery_allowed_cidr, strict=True)
        if network.prefixlen < 8 or network.is_loopback or network.is_multicast:
            raise ValueError("recovery CIDR must be a canonical management network (/8 or narrower)")
        if not 1 <= args.recovery_port <= 65535:
            raise ValueError("recovery port is outside the TCP range")
        if not (
            1 <= args.recovery_ca_tag <= 0x7FFFFFFF
            and 1 <= args.recovery_identity_tag <= 0x7FFFFFFF
        ):
            raise ValueError("recovery TLS tags must be positive int32 values")
        if len(
            {
                args.tls_ca_tag,
                args.tls_identity_tag,
                args.relay_ca_tag,
                args.artifact_ca_tag,
                args.recovery_ca_tag,
                args.recovery_identity_tag,
            }
        ) != 6:
            raise ValueError("normal OTA and recovery TLS tags must be distinct")
    elif any(recovery_inputs) or args.recovery_allowed_cidr:
        raise ValueError("recovery inputs require --enable-network-recovery")
    if not all(
        1 <= key_id <= 0x3FFFFFFF
        for key_id in (args.command_key_psa_id, args.tls_key_psa_id)
    ):
        raise ValueError("key ID is outside the PSA user range")
    if args.command_key_psa_id == args.tls_key_psa_id:
        raise ValueError("command and TLS keys must use distinct PSA key IDs")
    try:
        command_key = base64.b64decode(args.command_public_key_base64, validate=True)
    except binascii.Error as error:
        raise ValueError("command public key is not canonical base64") from error
    if len(command_key) != 32 or base64.b64encode(command_key).decode() != args.command_public_key_base64:
        raise ValueError("command public key must be exactly 32 bytes")
    if not re.fullmatch(r"[0-9a-f]{16}", args.marker_nonce):
        raise ValueError("factory completion nonce must be 8-byte lowercase hex")
    marker_nonce = int(args.marker_nonce, 16)
    validate_client_certificate_contract(
        args.client_cert, args.client_ca, args.tenant_id, args.executor_id
    )
    client_private_scalar = p256_private_scalar(args.client_key, args.client_cert)

    format_values = vars(args).copy()
    initial_cursor = ""
    if args.initial_command_cursor_file:
        cursor_record = json.loads(Path(args.initial_command_cursor_file).read_text())
        if (cursor_record.get("tenant_id") != args.tenant_id
                or cursor_record.get("executor_id") != args.executor_id
                or cursor_record.get("schema") != "otafleet.factory-command-cursor.v1"):
            raise ValueError("factory command cursor belongs to another identity")
        initial_cursor = cursor_record.get("cursor", "")
        if not isinstance(initial_cursor, str) or not re.fullmatch(r"[A-Za-z0-9_.=-]{1,1024}", initial_cursor):
            raise ValueError("invalid factory command cursor")
    format_values["initial_command_cursor"] = initial_cursor
    format_values["marker_nonce"] = marker_nonce
    format_values["wifi_ssid_c"] = c_hex_string(ssid)
    format_values["wifi_psk_bytes"] = ", ".join(
        f"0x{byte:02x}" for byte in psk
    )
    format_values["wifi_psk_length"] = len(psk)
    body = """/* Generated factory input. Never commit or retain this file. */
#ifndef OTAFLEET_PROVISIONING_BUNDLE_H_
#define OTAFLEET_PROVISIONING_BUNDLE_H_

#define OTAFLEET_CONTROL_HOST \"{control_host}\"
#define OTAFLEET_CONTROL_PORT \"443\"
#define OTAFLEET_CONTROL_RELAY_HOST \"{control_relay_host}\"
#define OTAFLEET_ARTIFACT_HOST \"{artifact_host}\"
#define OTAFLEET_TIME_HOST \"{time_host}\"
#define OTAFLEET_NETWORK_LINK \"{network_link}\"
#define OTAFLEET_NETWORK_MODE \"{network_mode}\"
#define OTAFLEET_WIFI_SSID {wifi_ssid_c}
#define OTAFLEET_WIFI_PSK_LENGTH {wifi_psk_length}
#define OTAFLEET_WIFI_PSK_BYTES {{ {wifi_psk_bytes} }}
#define OTAFLEET_DNS_OVERRIDE \"{dns_override}\"
#define OTAFLEET_DNS_FALLBACK \"{dns_fallback}\"
#define OTAFLEET_STATIC_IPV4 \"{static_ipv4}\"
#define OTAFLEET_STATIC_NETMASK \"{static_netmask}\"
#define OTAFLEET_STATIC_GATEWAY \"{static_gateway}\"
#define OTAFLEET_STATIC_DNS \"{static_dns}\"
#define OTAFLEET_TENANT_ID \"{tenant_id}\"
#define OTAFLEET_EXECUTOR_ID \"{executor_id}\"
#define OTAFLEET_INITIAL_COMMAND_CURSOR \"{initial_command_cursor}\"
#define OTAFLEET_TLS_CA_TAG {tls_ca_tag}
#define OTAFLEET_TLS_IDENTITY_TAG {tls_identity_tag}
#define OTAFLEET_RELAY_CA_TAG {relay_ca_tag}
#define OTAFLEET_ARTIFACT_CA_TAG {artifact_ca_tag}
#define OTAFLEET_RECOVERY_ENABLED {recovery_enabled}
#define OTAFLEET_RECOVERY_PORT {recovery_port}
#define OTAFLEET_RECOVERY_ALLOWED_CIDR "{recovery_allowed_cidr}"
#define OTAFLEET_RECOVERY_CA_TAG {recovery_ca_tag}
#define OTAFLEET_RECOVERY_IDENTITY_TAG {recovery_identity_tag}
#define OTAFLEET_COMMAND_KEY_NAME \"{command_key_name}\"
#define OTAFLEET_COMMAND_KEY_VERSION UINT64_C({command_key_version})
#define OTAFLEET_TLS_KEY_PSA_ID ((psa_key_id_t)0x{tls_key_psa_id:08x})
#define OTAFLEET_TLS_KEY_PSA_TYPE PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)
#define OTAFLEET_TLS_KEY_PSA_BITS 256
#define OTAFLEET_TLS_KEY_PSA_ALGORITHM PSA_ALG_ECDSA(PSA_ALG_ANY_HASH)
#define OTAFLEET_COMMAND_KEY_PSA_ID ((psa_key_id_t)0x{command_key_psa_id:08x})
#define OTAFLEET_PROVISION_MARKER_MAGIC UINT32_C(0x52504645)
#define OTAFLEET_PROVISION_MARKER_NONCE UINT64_C(0x{marker_nonce:016x})

""".format(
        **format_values,
        recovery_enabled=1 if args.enable_network_recovery else 0,
    )
    body += c_array("otafleet_server_ca", pem(args.server_ca, b"BEGIN CERTIFICATE"))
    body += c_array("otafleet_relay_ca", pem(args.relay_ca, b"BEGIN CERTIFICATE"))
    body += c_array("otafleet_artifact_ca", pem(args.artifact_ca, b"BEGIN CERTIFICATE"))
    body += c_array("otafleet_client_certificate", pem(args.client_cert, b"BEGIN CERTIFICATE"))
    body += c_array("otafleet_client_private_key_material", client_private_scalar)
    if args.enable_network_recovery:
        body += c_array(
            "otafleet_recovery_client_ca",
            pem(args.recovery_client_ca, b"BEGIN CERTIFICATE"),
        )
        body += c_array(
            "otafleet_recovery_server_certificate",
            pem(args.recovery_server_cert, b"BEGIN CERTIFICATE"),
        )
        body += c_array(
            "otafleet_recovery_server_private_key",
            pem(args.recovery_server_key, b"PRIVATE KEY"),
        )
    body += c_array("otafleet_command_public_key", command_key)
    body += "\n#endif /* OTAFLEET_PROVISIONING_BUNDLE_H_ */\n"

    output = Path(args.output)
    descriptor = os.open(output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "w", encoding="utf8", newline="\n") as stream:
        stream.write(body)
        stream.flush()
        os.fsync(stream.fileno())

    marker = struct.pack("<IiQ", 0x52504645, 0, marker_nonce)
    marker_descriptor = os.open(
        args.marker_output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600
    )
    with os.fdopen(marker_descriptor, "wb") as stream:
        stream.write(marker)
        stream.flush()
        os.fsync(stream.fileno())


if __name__ == "__main__":
    main()
