"""Synthetic point-of-observation tests. No physical traffic or device profile."""
import struct
import unittest

from scripts.read_rx_trace import lease_counts


CLIENT = b"\x02\x00\x00\x00\x00\x01"
SERVER = b"\x02\x00\x00\x00\x00\x02"


def checksum(buf):
    buf += bytes(len(buf) % 2)
    total = sum(int.from_bytes(buf[i:i+2], "big") for i in range(0, len(buf), 2))
    return struct.pack("!H", (-total) % 65535 or 65535)


def block(kind, body):
    body += bytes(-len(body) % 4)
    size = len(body) + 12
    return struct.pack("<II", kind, size) + body + struct.pack("<I", size)


def capture(*frames):
    head = block(0x0a0d0d0a, struct.pack("<IHHq", 0x1a2b3c4d, 1, 0, -1))
    head += block(1, struct.pack("<HHI", 1, 0, 65535))
    return head + b"".join(block(6, struct.pack("<5I", 0, 0, 0, len(f), len(f)) + f) for f in frames)


def frame(kind, xid=12, client=CLIENT, tagged=False, end=b"\xff"):
    reply = kind in (2, 5, 6)
    body = struct.pack("!BBBBI", 1 + reply, 1, 6, 0, xid) + bytes(20) + client + bytes(202)
    body += b"\x63\x82\x53\x63\x00\x01\x04\xff\xff\xff\x00\x35\x01" + bytes([kind]) + end
    udp = struct.pack("!HHH", 68 - reply, 67 + reply, 8 + len(body))
    ip = struct.pack("!BBHHHBB", 0x45, 0, len(body) + 28, 0, 0, 64, 17)
    addresses = bytes(4) + b"\xff" * 4
    payload = udp + checksum(addresses + b"\x00\x11" + udp[4:] + udp + bytes(2) + body) + body
    eth = b"\xff" * 6 + (SERVER if reply else client)
    if tagged:
        eth += b"\x81\x00\x00\x01"
    return eth + b"\x08\x00" + ip + checksum(ip + bytes(2) + addresses) + addresses + payload


class LeaseCapture(unittest.TestCase):
    def test_complete_exchange(self):
        for board in (CLIENT, bytes.fromhex("020000000005")):
            data = capture(*(frame(k, client=board) for k in (1, 2, 3, 5)))
            got = lease_counts(data, board)
            for key in ("discover", "offer", "request", "ack", "offer_after_discover", "ack_after_request"):
                self.assertEqual(got[key], 1)
            self.assertFalse(any(lease_counts(data, SERVER).values()))

    def test_wrong_order_transaction_or_client(self):
        got = lease_counts(capture(frame(2), frame(1), frame(2, 14), frame(2, client=SERVER),
                                   frame(5), frame(3), frame(6)), CLIENT)
        self.assertEqual((got["offer"], got["nak"]), (2, 1))
        self.assertEqual((got["offer_after_discover"], got["ack_after_request"]), (0, 0))

    def test_tags_damage_and_missing_terminator(self):
        bad_ip = bytearray(frame(2))
        bad_ip[24] ^= 1
        bad_udp = bytearray(frame(2))
        bad_udp[-3] ^= 1
        missing = bytearray(frame(2))
        missing[40:42] = bytes(2)
        raw = capture(frame(1), frame(2, tagged=True), frame(2)[:-1], bad_ip, bad_udp,
                      frame(2, end=b""), frame(2, end=b"\x35\x01\x02\xff"), missing)
        got = lease_counts(raw, CLIENT)
        self.assertEqual((got["offer"], got["tagged_reply"], got["truncated"], got["bad_reply"]),
                         (1, 1, 1, 5))

    def test_separate_sections_and_missing_identity(self):
        for data in (b"", capture(frame(1)) + capture(frame(2)), capture(frame(2))[:-1]):
            with self.assertRaises(ValueError):
                lease_counts(data, CLIENT)
        for client in (b"", bytes(6), b"\xff" * 6):
            with self.assertRaises(ValueError):
                lease_counts(capture(frame(2)), client)
