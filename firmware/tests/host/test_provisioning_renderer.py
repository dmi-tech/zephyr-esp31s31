"""Factory bundle renderer regressions; uses synthetic inputs only."""

import base64
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class ProvisioningRendererTest(unittest.TestCase):
    script = Path(__file__).resolve().parents[2] / "scripts" / "render_provisioning.py"
    tenant_id = "11111111-1111-4111-8111-111111111111"
    executor_id = "372abaee-f221-4b9c-bffc-77357ea63b10"

    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary_directory.name)
        self.ca = self.directory / "ca.pem"
        self.ca_key = self.directory / "ca.key"
        self.server_ca = self.directory / "server-ca.pem"
        self.server_ca_key = self.directory / "server-ca.key"
        self.certificate = self.directory / "device.pem"
        self.key = self.directory / "device.key"
        subprocess.run(
            [
                "openssl", "req", "-x509", "-newkey", "ec",
                "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                "-keyout", str(self.ca_key), "-out", str(self.ca),
                "-days", "1", "-subj", "/CN=OTAFleet renderer test CA",
            ],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            [
                "openssl", "req", "-x509", "-newkey", "ec",
                "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                "-keyout", str(self.server_ca_key), "-out", str(self.server_ca),
                "-days", "1", "-subj", "/CN=OTAFleet renderer server test CA",
            ],
            check=True,
            capture_output=True,
        )
        self._issue_identity(
            f"spiffe://otafleet/tenant/{self.tenant_id}/ota-executor/{self.executor_id}"
        )
        self.key.chmod(0o600)

    def tearDown(self):
        self.temporary_directory.cleanup()

    def _write_pem(self, name, kind):
        path = self.directory / name
        path.write_text(
            f"-----BEGIN {kind}-----\n" + "A" * 96 + f"\n-----END {kind}-----\n",
            encoding="ascii",
        )
        path.chmod(0o600)
        return path

    def _issue_identity(self, uri):
        csr = self.directory / "device.csr"
        extension = self.directory / "device.ext"
        subprocess.run(
            [
                "openssl", "req", "-new", "-newkey", "ec",
                "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                "-keyout", str(self.key), "-out", str(csr),
                "-subj", f"/CN={self.executor_id}",
            ],
            check=True,
            capture_output=True,
        )
        extension.write_text(
            "basicConstraints=critical,CA:FALSE\n"
            "keyUsage=critical,digitalSignature\n"
            "extendedKeyUsage=clientAuth\n"
            f"subjectAltName=URI:{uri}\n",
            encoding="ascii",
        )
        subprocess.run(
            [
                "openssl", "x509", "-req", "-in", str(csr),
                "-CA", str(self.ca), "-CAkey", str(self.ca_key),
                "-CAcreateserial", "-out", str(self.certificate),
                "-days", "1", "-extfile", str(extension),
            ],
            check=True,
            capture_output=True,
        )

    def _command(self):
        return [
            "python3", str(self.script),
            "--output", str(self.directory / "bundle.h"),
            "--marker-output", str(self.directory / "marker.bin"),
            "--marker-nonce", "0123456789abcdef",
            "--control-host", "ota-gateway.dmi.com.vn",
            "--control-relay-host", "fw.dmi.io.vn",
            "--artifact-host", "fw.dmi.io.vn",
            "--time-host", "time.cloudflare.com",
            "--tenant-id", self.tenant_id,
            "--executor-id", self.executor_id,
            "--server-ca", str(self.server_ca),
            "--client-ca", str(self.ca),
            "--relay-ca", str(self.ca),
            "--artifact-ca", str(self.ca),
            "--client-cert", str(self.certificate),
            "--client-key", str(self.key),
            "--command-public-key-base64", base64.b64encode(bytes(range(32))).decode(),
            "--command-key-name", "dmi-production-component-key",
            "--command-key-version", "1",
        ]

    def test_public_endpoints_and_separate_ca_tags_are_rendered_owner_only(self):
        subprocess.run(self._command(), check=True, capture_output=True, text=True)

        bundle = self.directory / "bundle.h"
        body = bundle.read_text(encoding="utf8")
        self.assertIn('#define OTAFLEET_CONTROL_RELAY_HOST "fw.dmi.io.vn"', body)
        self.assertIn('#define OTAFLEET_ARTIFACT_HOST "fw.dmi.io.vn"', body)
        self.assertNotIn("ota.dmi.io.vn", body)
        self.assertIn("#define OTAFLEET_RELAY_CA_TAG 4103", body)
        self.assertIn("#define OTAFLEET_ARTIFACT_CA_TAG 4104", body)
        self.assertIn("#define OTAFLEET_TLS_KEY_PSA_ID ((psa_key_id_t)0x0e0a0102)", body)
        self.assertIn("otafleet_client_private_key_material[]", body)
        self.assertNotIn("BEGIN PRIVATE KEY", body)
        self.assertIn("otafleet_relay_ca[]", body)
        self.assertIn("otafleet_artifact_ca[]", body)
        self.assertEqual(os.stat(bundle).st_mode & 0o777, 0o600)
        self.assertEqual((self.directory / "marker.bin").stat().st_size, 16)

    def test_duplicate_normal_tls_tags_fail_closed(self):
        result = subprocess.run(
            self._command() + ["--artifact-ca-tag", "4103"],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must be distinct", result.stderr)

    def test_release_verification_authority_is_not_a_command_key(self):
        command = self._command()
        command[command.index("--command-key-name") + 1] = (
            "production-quick:mender-import"
        )
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("invalid command trust key identity", result.stderr)

    def test_six_distinct_recovery_tags_are_accepted(self):
        recovery_ca = self._write_pem("recovery-ca.pem", "CERTIFICATE")
        recovery_cert = self._write_pem("recovery-cert.pem", "CERTIFICATE")
        recovery_key = self._write_pem("recovery.key", "PRIVATE KEY")
        subprocess.run(
            self._command()
            + [
                "--enable-network-recovery",
                "--recovery-allowed-cidr", "10.0.0.0/24",
                "--recovery-client-ca", str(recovery_ca),
                "--recovery-server-cert", str(recovery_cert),
                "--recovery-server-key", str(recovery_key),
            ],
            check=True,
            capture_output=True,
            text=True,
        )

    def test_tls_and_command_psa_key_ids_must_be_distinct(self):
        result = subprocess.run(
            self._command() + ["--tls-key-psa-id", "0x0e0a0101"],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must use distinct PSA key IDs", result.stderr)

    def test_client_certificate_must_match_private_key(self):
        other_key = self.directory / "other.key"
        subprocess.run(
            [
                "openssl", "genpkey", "-algorithm", "EC", "-pkeyopt",
                "ec_paramgen_curve:prime256v1", "-out", str(other_key),
            ],
            check=True,
            capture_output=True,
        )
        result = subprocess.run(
            [
                value if value != str(self.key) else str(other_key)
                for value in self._command()
            ],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("does not match", result.stderr)

    def test_legacy_spiffe_namespace_is_rejected_before_render(self):
        self._issue_identity(
            f"spiffe://edgefleet/tenant/{self.tenant_id}/ota-executor/{self.executor_id}"
        )
        result = subprocess.run(self._command(), capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("exact OTAFleet executor SPIFFE URI", result.stderr)

    def test_client_issuer_cannot_be_substituted_for_server_trust(self):
        command = self._command()
        command[command.index("--client-ca") + 1] = str(self.server_ca)
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not a valid TLS client", result.stderr)


if __name__ == "__main__":
    unittest.main()
