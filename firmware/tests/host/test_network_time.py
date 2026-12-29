#!/usr/bin/env python3
"""NTP bootstrap must match the IPv4-only direct-device uplink."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class NetworkTimeTests(unittest.TestCase):
    def test_all_ipv4_answers_share_one_deadline(self):
        source = (ROOT / "apps/ota/integration/src/otafleet_network_time.c").read_text()
        self.assertIn(".ai_family = AF_INET", source)
        self.assertIn(".ai_socktype = SOCK_DGRAM", source)
        self.assertIn(".ai_protocol = IPPROTO_UDP", source)
        self.assertIn("candidate = candidate->ai_next", source)
        self.assertIn("started_ms = k_uptime_get()", source)
        self.assertIn("started_ms > INT64_MAX - (int64_t)timeout_ms", source)
        self.assertIn("deadline = started_ms + (int64_t)timeout_ms", source)
        self.assertIn("remaining_ms = deadline - k_uptime_get()", source)
        self.assertIn("sntp_simple_addr(", source)

    def test_runtime_uses_the_bounded_ipv4_resolver(self):
        runtime = (ROOT / "apps/device_runtime/src/main.c").read_text()
        self.assertIn("otafleet_network_time_sync_ipv4(", runtime)
        self.assertNotIn("sntp_simple(provisioning->time_host", runtime)


if __name__ == "__main__":
    unittest.main()
