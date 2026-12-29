"""Regression test: server trust must not be substituted with client issuance trust."""

from __future__ import annotations

import socket
import ssl
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "verify_endpoint_tls.py"
HOST = "control.otafleet.test"


def command(*arguments: str) -> None:
    subprocess.run(arguments, check=True, capture_output=True)


class EndpointTLSPreflightTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary_directory.name)
        self.server_ca, self.server_ca_key = self.ca("server")
        self.client_ca, self.client_ca_key = self.ca("client")
        self.server_cert, self.server_key = self.server()
        self.client_cert, self.client_key = self.client()

    def tearDown(self) -> None:
        self.temporary_directory.cleanup()

    def ca(self, name: str) -> tuple[Path, Path]:
        certificate = self.directory / f"{name}-ca.pem"
        key = self.directory / f"{name}-ca.key"
        command(
            "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(key), "-out", str(certificate), "-days", "1",
            "-subj", f"/CN={name} provisioning CA",
            "-addext", "basicConstraints=critical,CA:TRUE",
        )
        return certificate, key

    def issue(
        self, name: str, ca: Path, ca_key: Path, extension_text: str
    ) -> tuple[Path, Path]:
        certificate = self.directory / f"{name}.pem"
        key = self.directory / f"{name}.key"
        csr = self.directory / f"{name}.csr"
        extension = self.directory / f"{name}.ext"
        extension.write_text(extension_text, encoding="ascii")
        command(
            "openssl", "req", "-new", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(key), "-out", str(csr), "-subj", f"/CN={name}",
        )
        command(
            "openssl", "x509", "-req", "-in", str(csr), "-CA", str(ca),
            "-CAkey", str(ca_key), "-CAcreateserial", "-out", str(certificate),
            "-days", "1", "-extfile", str(extension),
        )
        return certificate, key

    def server(self) -> tuple[Path, Path]:
        return self.issue(
            "server", self.server_ca, self.server_ca_key,
            "basicConstraints=critical,CA:FALSE\n"
            "keyUsage=critical,digitalSignature,keyEncipherment\n"
            "extendedKeyUsage=serverAuth\n"
            f"subjectAltName=DNS:{HOST}\n",
        )

    def client(self) -> tuple[Path, Path]:
        return self.issue(
            "client", self.client_ca, self.client_ca_key,
            "basicConstraints=critical,CA:FALSE\n"
            "keyUsage=critical,digitalSignature\n"
            "extendedKeyUsage=clientAuth\n",
        )

    def invoke(self, port: int, ca: Path, host: str = HOST):
        return subprocess.run(
            [
                "python3", str(SCRIPT), "--host", host,
                "--connect-host", "127.0.0.1", "--port", str(port),
                "--ca-file", str(ca), "--client-certificate", str(self.client_cert),
                "--client-key", str(self.client_key),
            ],
            capture_output=True,
            text=True,
        )

    def with_server(self, callback):
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(str(self.server_cert), str(self.server_key))
        failures: list[Exception] = []

        def serve() -> None:
            try:
                raw, _ = listener.accept()
                try:
                    with context.wrap_socket(raw, server_side=True):
                        pass
                finally:
                    raw.close()
            except ssl.SSLError:
                pass
            except Exception as error:  # pragma: no cover - assertion below
                failures.append(error)
            finally:
                listener.close()

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        result = callback(listener.getsockname()[1])
        thread.join(timeout=5)
        self.assertFalse(thread.is_alive())
        self.assertFalse(failures)
        return result

    def test_accepts_the_explicit_server_ca_with_the_exact_sni_hostname(self) -> None:
        result = self.with_server(lambda port: self.invoke(port, self.server_ca))
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_rejects_a_client_issuer_ca_when_it_does_not_authenticate_the_server(self) -> None:
        result = self.with_server(lambda port: self.invoke(port, self.client_ca))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Endpoint TLS preflight failed", result.stderr)

    def test_rejects_an_unexpected_server_hostname(self) -> None:
        result = self.with_server(
            lambda port: self.invoke(port, self.server_ca, "other.otafleet.test")
        )
        self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
