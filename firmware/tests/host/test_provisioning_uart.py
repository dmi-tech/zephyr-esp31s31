"""Provision completion must survive USB reset without accepting stale markers."""
import importlib.util
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / 'scripts/wait_for_provisioning_uart.py'
spec = importlib.util.spec_from_file_location('provision_uart', SCRIPT)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class Stream:
    def __init__(self, lines):
        self.lines = iter(lines)

    def __enter__(self):
        return self

    def __exit__(self, *args):
        return False

    def readline(self):
        value = next(self.lines, b'')
        if isinstance(value, Exception):
            raise value
        return value


class ProvisioningUARTTest(unittest.TestCase):
    def run_wait(self, openings):
        args = SimpleNamespace(port='/dev/serial/by-id/test', executor='device',
                               nonce='0123456789abcdef', timeout=5)
        tick = iter(n / 10 for n in range(1000))
        with patch.object(module, 'parse_args', return_value=args), \
             patch.object(module.serial, 'Serial', side_effect=openings), \
             patch.object(module.time, 'monotonic', side_effect=lambda: next(tick)), \
             patch.object(module.time, 'sleep'), patch('builtins.print'):
            return module.main()

    def test_port_reenumerates_then_reports_matching_completion(self):
        marker = b'OTAFLEET_PROVISIONING_COMPLETE executor=device nonce=0123456789abcdef\n'
        self.assertEqual(self.run_wait([FileNotFoundError(), Stream([marker])]), 0)

    def test_reconnect_after_read_failure(self):
        marker = b'\x1b[32m[log] OTAFLEET_PROVISIONING_COMPLETE executor=device nonce=0123456789abcdef\x1b[0m\n'
        self.assertEqual(self.run_wait([Stream([OSError()]), Stream([marker])]), 0)

    def test_stale_nonce_does_not_complete(self):
        self.assertEqual(self.run_wait([Stream([
            b'OTAFLEET_PROVISIONING_COMPLETE executor=device nonce=ffffffffffffffff\n'
        ])]), 1)

    def test_port_never_returns_has_bounded_timeout(self):
        self.assertEqual(self.run_wait([FileNotFoundError()] * 100), 1)

    def test_device_failure_is_terminal(self):
        self.assertEqual(self.run_wait([Stream([
            b'OTAFLEET_PROVISIONING_FAILED nonce=0123456789abcdef\n'
        ])]), 1)


if __name__ == '__main__':
    unittest.main()
