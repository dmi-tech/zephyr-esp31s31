#!/usr/bin/env python3
"""Regression checks for persisted factory/runtime provisioning keys."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class ProvisioningSettingsContractTests(unittest.TestCase):
    def test_factory_entrypoint_requires_separate_server_client_relay_and_artifact_ca(self):
        entrypoint = (ROOT / "scripts/provision.sh").read_text(encoding="utf8")
        for required in (
            "OTAFLEET_SERVER_CA_FILE",
            "OTAFLEET_CLIENT_CA_FILE",
            "OTAFLEET_RELAY_CA_FILE",
            "OTAFLEET_ARTIFACT_CA_FILE",
            '--client-ca "${OTAFLEET_CLIENT_CA_FILE}"',
            '--control-relay-host "${CONTROL_RELAY_HOST}"',
            '--relay-ca "${OTAFLEET_RELAY_CA_FILE}"',
            '--artifact-ca "${OTAFLEET_ARTIFACT_CA_FILE}"',
            '--field control_host',
            '--field control_relay_host',
            '--field time_host',
            'explicit endpoint mode requires CONTROL_HOST, ARTIFACT_HOST and TIME_HOST',
        ):
            self.assertIn(required, entrypoint)

        self.assertIn("verify_endpoint_tls control", entrypoint)
        self.assertIn("--client-certificate \"${OTAFLEET_CLIENT_CERT_FILE}\"", entrypoint)
        self.assertIn("verify_endpoint_tls relay", entrypoint)
        self.assertIn("verify_endpoint_tls artifact", entrypoint)

    def test_tls_psa_key_id_is_legacy_input_not_new_runtime_state(self):
        runtime = (ROOT / "apps/ota/provisioning/src/ota_provisioning.c").read_text(
            encoding="utf8"
        )
        provisioner = (ROOT / "apps/provisioner/src/main.c").read_text(
            encoding="utf8"
        )

        self.assertIn('strcmp(name, "tls_key_psa_id") == 0', runtime)
        self.assertIn("PSA_KEY_ID_USER_MIN", runtime)
        self.assertNotIn(
            'SAVE_NUMBER("tls_key_psa_id", OTAFLEET_TLS_KEY_PSA_ID)',
            provisioner,
        )

    def test_runtime_uses_a_bounded_default_network_link_copy(self):
        runtime = (ROOT / "apps/ota/provisioning/src/ota_provisioning.c").read_text(
            encoding="utf8"
        )
        normalized = " ".join(runtime.split())

        self.assertIn('#define OTAFLEET_NETWORK_LINK_ETHERNET "ethernet"', normalized)
        self.assertIn(
            "BUILD_ASSERT(sizeof(OTAFLEET_NETWORK_LINK_ETHERNET) <=",
            normalized,
        )
        self.assertIn(
            "memcpy(loaded.network_link, OTAFLEET_NETWORK_LINK_ETHERNET,",
            normalized,
        )
        self.assertNotIn("strcpy(", runtime)

    def test_runtime_rejects_unterminated_text_before_using_it(self):
        runtime = (ROOT / "apps/ota/provisioning/src/ota_provisioning.c").read_text(
            encoding="utf8"
        )

        normalized = " ".join(runtime.split())
        guard = "if (provisioning == NULL || !provisioning_strings_terminated(provisioning))"
        self.assertIn("static bool provisioning_strings_terminated(", runtime)
        self.assertIn(guard, normalized)
        self.assertLess(normalized.index(guard), normalized.index("const bool dhcp"))
        for field in (
            "control_host",
            "control_port",
            "artifact_host",
            "network_link",
            "tenant_id",
            "executor_id",
            "command_key_name",
        ):
            self.assertIn(f"terminated_string(provisioning->{field}", runtime)


if __name__ == "__main__":
    unittest.main()
