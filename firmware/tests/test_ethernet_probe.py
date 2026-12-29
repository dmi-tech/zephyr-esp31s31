"""Host validation for the isolated board-ethernet build and its USB evidence."""
import struct
import unittest
import zlib

from scripts.diagnostic_config import check_extra, check_resolved
from scripts.read_rx_trace import ethernet_snapshots, sector_snapshots


class EthernetProbe(unittest.TestCase):
    def test_private_schedule_and_isolation(self):
        keys = ("USB_CLOCK=y", "LINK_CHECK=y", "DHCP_RETRY=y", "RX_SNAPSHOT=y",
                'LAB_IPV4=""', 'LAB_PROFILE_OFFSET=0x1000')
        for slot, total in (("0x2000", 85), ("0x3000", 130)):
            extra = "".join(f"CONFIG_DMIS31_{k}\n" for k in (
                *keys, "USB_CLOCK_OFFSET=" + slot, f"RX_SECONDS={total}"))
            values = check_extra(extra, "board-ethernet")
            enabled = ("DMIS31_RX_TRACE", "NET_STATISTICS_IPV4", "NET_STATISTICS_PER_INTERFACE",
                       "NET_DHCPV4_ACCEPT_UNICAST", "NET_STATISTICS_UDP", "NET_UDP_CHECKSUM")
            config = extra + "".join(f"CONFIG_{k}=y\n" for k in enabled)
            check_resolved(config, values)
            with self.assertRaises(ValueError):
                check_resolved(config.replace(f"RX_SECONDS={total}", "RX_SECONDS=1"), values)
            for invalid in ("VOICE_IDLE_SECONDS=30", "USB_TRACE=y", "TURN_AUDIO=y",
                            "LAN_POLL_MS=0", "LOCAL_WAKE_IDLE=y"):
                with self.assertRaises(ValueError):
                    check_extra(extra + f"CONFIG_DMIS31_{invalid}", "board-ethernet")
            with self.assertRaises(ValueError):
                check_extra(extra.replace("CONFIG_DMIS31_RX_SNAPSHOT=y\n", ""), "board-ethernet")

    def test_milestones_are_ordered_and_complete(self):
        for stage in range(5):
            times = [100 * (i + 1) if i <= stage else 0 for i in range(5)]
            raw = self.record(stage, times, 0 if stage == 4 else -1)
            rows, result = ethernet_snapshots(raw)
            self.assertEqual((rows, result["stage"]), ([], stage))
            with self.assertRaises(ValueError):
                sector_snapshots(raw)
        for invalid in (self.record(1, [50, 1, 0, 0, 0], -1),
                        self.record(2, [1, 2, 3, 4, 0], -1),
                        self.record(4, [1, 2, 3, 4, 5], -1),
                        self.record(3, [1, 2, 3, 4, 0], 0)):
            with self.assertRaises(ValueError):
                ethernet_snapshots(invalid)

    @staticmethod
    def record(stage, times, code):
        body = struct.pack("!4sIIi18I", b"S31N", 1, stage, code, 1000, *times, 10, 1, *([0]*10))
        data = body + struct.pack("!I", zlib.crc32(body))
        return bytes(16) + b"\xff"*48 + data + b"\xff"*(4096-64-len(data))

    def test_reject_damage_and_unrelated_bytes(self):
        for index in (0, 45, 66, 132, 154, 205, 4095):
            raw = bytearray(self.record(0, [10, 0, 0, 0, 0], -1))
            raw[index] ^= 1
            with self.assertRaises(ValueError):
                ethernet_snapshots(raw)

    def test_software_checksums_require_the_full_native_checksum_chain(self):
        flag = "CONFIG_DMIS31_RX_SW_CHECKSUM=y\n"
        with self.assertRaises(ValueError):
            check_extra(flag, "robot-turns")
        config = flag + "".join(f"CONFIG_DMIS31_{line}\n" for line in
            ["USB_CLOCK=y", "USB_CLOCK_OFFSET=0x2000", "LINK_CHECK=y", "DHCP_RETRY=y"])
        overrides = check_extra(config, "robot-turns")
        flags = ("ETH_ESP32", "NET_TCP_CHECKSUM", "NET_UDP_CHECKSUM", "NET_DHCPV4_ACCEPT_UNICAST",
                 "NET_STATISTICS_PER_INTERFACE", "NET_STATISTICS_UDP")
        resolved = config + "CONFIG_DMIS31_LAB_PROFILE_OFFSET=0\n" + "".join(
            f"CONFIG_{name}=y\n" for name in flags)
        check_resolved(resolved, overrides)
        for bad in (resolved.replace(flag, ""), resolved.replace("NET_TCP_CHECKSUM=y", "NET_TCP_CHECKSUM=n"),
                    resolved.replace("NET_UDP_CHECKSUM=y", "NET_UDP_CHECKSUM=n"),
                    resolved + "CONFIG_NET_UDP_MISSING_CHECKSUM=y\n", resolved + "CONFIG_NET_CHECKSUM_OFFLOAD=y\n"):
            with self.assertRaises(ValueError):
                check_resolved(bad, overrides)
        with self.assertRaises(ValueError):
            check_resolved(resolved, check_extra(config.replace(flag, ""), "robot-turns"))

    @staticmethod
    def observation(speed=10, full=1, bmcr=0x1100, **changes):
        from scripts.read_rx_trace import MAC_FIELDS
        raw = bytearray(EthernetProbe.record(0, [1, 0, 0, 0, 0], -1))
        struct.pack_into("!III", raw, 64 + 4 + 9*4, speed, full, 0)
        struct.pack_into("!I", raw, 64 + 4 + 16*4, bmcr)
        struct.pack_into("!I", raw, 152, zlib.crc32(raw[64:152]))
        vals = dict(mac_version=1, phy_id1=0x1c, phy_id2=0xc816, interface=4, mac_speed=speed or 10,
                    mac_full=full, divider=19, clock_external=1, clock_pad=1, mac_rx=1,
                    broadcast_allowed=1, dma_missed=(3 << 17) | 2)
        vals.update(changes)
        extra = b"S31E" + struct.pack("!21I", *(vals.get(k, 0) for k in MAC_FIELDS))
        raw[160:252] = extra + struct.pack("!I", zlib.crc32(extra))
        return raw

    def test_mac_and_phy_match_at_both_speeds(self):
        for args in ({}, dict(speed=100, full=0, bmcr=0x3000, divider=1)):
            _, row = ethernet_snapshots(self.observation(**args))
            for key in ("rtl8201", "divider_matches_link", "phy_matches_link", "mac_matches_link"):
                self.assertEqual(row[key], 1)
            self.assertEqual((row["fifo_overflow"], row["missed"]), (3, 2))

    def test_unknown_phy_and_disagreement_are_distinct(self):
        for value in (0xffffffff, 0x2000):
            _, row = ethernet_snapshots(self.observation(phy_id1=value))
            self.assertNotIn("phy_matches_link", row)
        _, down = ethernet_snapshots(self.observation(speed=0))
        self.assertNotIn("mac_matches_link", down)
        _, row = ethernet_snapshots(self.observation(bmcr=0x3100, mac_speed=100, divider=1))
        self.assertEqual([row[k] for k in ("phy_matches_link", "mac_matches_link", "divider_matches_link")],
                         [0, 0, 0])

    def test_invalid_mac_evidence(self):
        for attrs in (dict(mac_full=2), dict(mac_rx=2), dict(tagged_reply=1),
                      dict(mac_version=0), dict(divider=32), dict(phy_id1=0x10000)):
            with self.assertRaises(ValueError):
                ethernet_snapshots(self.observation(**attrs))
        for i in (159, 160, 202, 251, 252):
            raw = self.observation()
            raw[i] ^= 1
            with self.assertRaises(ValueError):
                ethernet_snapshots(raw)
