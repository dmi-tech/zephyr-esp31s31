#!/usr/bin/env python3
"""Decode only S31 diagnostic counters from a PktMon capture or a spent UTC sector."""
import argparse
import struct
import sys
import zlib
from pathlib import Path

FIELDS = ("s speed full drops tx_udp rx_udp bad_udp rx_bytes tx_bytes header match "
          "ipv4 ip_drop udp_drop frames error crc receive overflow good_reply bad_reply").split()
# These describe the v1 wire/flash layout. The actual sampling schedule is
# supplied by the device profile, never assumed by the reader.
MAGIC = b"S31\x01"
WIRE = struct.Struct(f"!{len(FIELDS)}I")
CRC = struct.Struct("!I")
RECORD_BYTES = len(MAGIC) + WIRE.size + CRC.size
CLOCK_BYTES = struct.calcsize("<4sIII")
SECTOR_BYTES = 4096
PAGE_BYTES = 256
MAX_UPTIME = 300  # v1 upper bound, independent of the configured schedule


def sector_snapshots(raw):
    """Validate the entire one-use scratch sector before disclosing any counters."""
    if len(raw) != SECTOR_BYTES or raw[:CLOCK_BYTES] != bytes(CLOCK_BYTES):
        raise ValueError("not the consumed UTC sector")
    blank = bytearray(raw)
    rows = []
    for page in range(1, SECTOR_BYTES // PAGE_BYTES):
        offset = page * PAGE_BYTES
        block = raw[offset:offset + RECORD_BYTES]
        if block == b"\xff" * RECORD_BYTES:
            break
        if (not block.startswith(MAGIC) or
                zlib.crc32(block[:-CRC.size]) != CRC.unpack_from(block, -CRC.size)[0]):
            raise ValueError("damaged diagnostic slot")
        row = dict(zip(FIELDS, WIRE.unpack_from(block, len(MAGIC)), strict=True))
        if (not 1 <= row["s"] < MAX_UPTIME or row["speed"] not in (0, 10, 100)
                or row["full"] > 1 or (rows and row["s"] < rows[-1]["s"])):
            raise ValueError("invalid counter metadata")
        rows.append(row)
        blank[offset:offset + RECORD_BYTES] = b"\xff" * RECORD_BYTES
    if blank[CLOCK_BYTES:] != b"\xff" * (SECTOR_BYTES - CLOCK_BYTES):
        raise ValueError("unexpected scratch data")
    return rows


PROBE_OFFSET = 64
PROBE_FIELDS = ("version stage error uptime_ms ready_ms address_ms dns_ms tcp_ms tls_ms speed full "
                "dhcp_state tx_udp rx_udp frames crc bmcr bmsr_latch bmsr anar anlpar").split()
PROBE_WIRE = struct.Struct("!IIi" + "I" * (len(PROBE_FIELDS) - 3))


# Optional S31E extension in the reserved first flash page. Existing S31N
# records remain valid. Bit fields below follow the pinned S31 MAC/DMA HAL.
MAC_OFFSET = 160
MAC_FIELDS = ("mac_version phy_id1 phy_id2 mac_rx mac_speed mac_full broadcast_allowed "
              "rx_ip_check drop_ip_errors interface clock_external clock_pad divider dma_missed "
              "broadcast multicast tagged arp ipv4_frames tagged_reply max_header_bytes").split()
MAC_WIRE = struct.Struct("!" + "I" * len(MAC_FIELDS))
MDIO_UNAVAILABLE = 0xffffffff
RTL8201_OUI = 0x732
RTL8201_MODEL = 1
S31_RMII_INTERFACE = 4
RMII_REF_HZ = 50_000_000
MII_BUS_BITS = 4
BMCR_SPEED_100 = 1 << 13
BMCR_FULL_DUPLEX = 1 << 8


def _mac_observation(blank, row):
    end = MAC_OFFSET + 4 + MAC_WIRE.size + CRC.size
    data = blank[MAC_OFFSET:end]
    if data == b"\xff" * len(data):
        return
    if (data[:4] != b"S31E" or
            zlib.crc32(data[:-CRC.size]) != CRC.unpack_from(data, len(data) - CRC.size)[0]):
        raise ValueError("damaged Ethernet MAC result")
    fields = dict(zip(MAC_FIELDS, MAC_WIRE.unpack_from(data, 4), strict=True))
    flags = ("mac_rx", "mac_full", "broadcast_allowed", "rx_ip_check",
             "drop_ip_errors", "clock_external", "clock_pad")
    if (fields["mac_version"] != 1 or any(fields[k] > 1 for k in flags) or
            fields["mac_speed"] not in (10, 100, 1000) or fields["interface"] > 7 or
            fields["divider"] > 31 or fields["tagged_reply"] > fields["tagged"] or
            any(fields[k] > 0xffff and fields[k] != MDIO_UNAVAILABLE for k in ("phy_id1", "phy_id2"))):
        raise ValueError("invalid Ethernet MAC result")
    missed = fields.pop("dma_missed")
    fields["missed"] = missed & 0xffff
    fields["missed_wrap"] = (missed >> 16) & 1
    fields["fifo_overflow"] = (missed >> 17) & 0x7ff
    fields["fifo_wrap"] = (missed >> 28) & 1
    id1, id2 = fields["phy_id1"], fields["phy_id2"]
    if MDIO_UNAVAILABLE not in (id1, id2) and (id1, id2) not in ((0, 0), (0xffff, 0xffff)):
        oui = (id1 << 6) | (id2 >> 10)
        fields["rtl8201"] = int(oui == RTL8201_OUI and (id2 >> 4) & 0x3f == RTL8201_MODEL)
    speed, full, bmcr = row["speed"], row["full"], row["bmcr"]
    if speed:
        fields["mac_matches_link"] = int((fields["mac_speed"], fields["mac_full"]) == (speed, full))
        if fields["interface"] == S31_RMII_INTERFACE:
            mii_hz = speed * 1_000_000 // MII_BUS_BITS
            fields["divider_matches_link"] = int((fields["divider"] + 1) * mii_hz == RMII_REF_HZ)
        if fields.get("rtl8201") and bmcr not in (MDIO_UNAVAILABLE, 0xffff):
            realtek_speed = 100 if bmcr & BMCR_SPEED_100 else 10
            fields["phy_matches_link"] = int((realtek_speed, bool(bmcr & BMCR_FULL_DUPLEX)) == (speed, full))
    row.update(fields)
    blank[MAC_OFFSET:end] = b"\xff" * len(data)


def ethernet_snapshots(raw):
    """Read one offline S31N result plus the existing per-interval counters."""
    if len(raw) != SECTOR_BYTES:
        raise ValueError("invalid Ethernet sector length")
    end = PROBE_OFFSET + 4 + PROBE_WIRE.size + CRC.size
    result = raw[PROBE_OFFSET:end]
    if result == b"\xff" * len(result):
        return sector_snapshots(raw), None
    if (result[:4] != b"S31N" or
            zlib.crc32(result[:-CRC.size]) != CRC.unpack_from(result, -CRC.size)[0]):
        raise ValueError("damaged Ethernet result")
    row = dict(zip(PROBE_FIELDS, PROBE_WIRE.unpack_from(result, 4), strict=True))
    stage = row["stage"]
    times = [row[key] for key in ("ready_ms", "address_ms", "dns_ms", "tcp_ms", "tls_ms")]
    completed = times[:stage + 1]
    if (row["version"] != 1 or stage >= len(times) or
            completed != sorted(completed) or any(times[stage + 1:]) or
            not completed[0] or completed[-1] > row["uptime_ms"] or
            (row["error"] == 0) != (stage == len(times) - 1) or
            row["speed"] not in (0, 10, 100) or row["full"] > 1 or
            any(row[key] > 0xffff and row[key] != 0xffffffff for key in PROBE_FIELDS[-5:])):
        raise ValueError("invalid Ethernet result")
    blank = bytearray(raw)
    blank[PROBE_OFFSET:end] = b"\xff" * len(result)
    _mac_observation(blank, row)
    return sector_snapshots(blank), row


def packets(raw, *, single_section=False):
    """Read little-endian pcapng Enhanced Packet Blocks with Ethernet links."""
    offset = 0
    section = False
    ethernet = set()
    index = 0
    while offset + 12 <= len(raw):
        kind, size = struct.unpack_from("<II", raw, offset)
        if size < 12 or size % 4 or offset + size > len(raw):
            raise ValueError("invalid block length")
        end = offset + size - 4
        if struct.unpack_from("<I", raw, end)[0] != size:
            raise ValueError("invalid block trailer")
        if kind == 0x0A0D0D0A:
            if size < 28 or raw[offset + 8:offset + 12] != b"\x4d\x3c\x2b\x1a":
                raise ValueError("not a little-endian section")
            if single_section and section:
                raise ValueError('one capture section required')
            section = True
            ethernet.clear()
            index = 0
        elif kind == 1 and size >= 20:
            if struct.unpack_from("<H", raw, offset + 8)[0] == 1:
                ethernet.add(index)
            index += 1
        elif kind == 6 and size >= 32:
            interface, _, _, captured, length = struct.unpack_from("<5I", raw, offset+8)
            if offset + 28 + captured > end or captured > length:
                raise ValueError("truncated frame")
            if interface in ethernet:
                yield raw[offset+28:offset+28+captured]
        offset += size
    if single_section and not (section and ethernet):
        raise ValueError('Ethernet capture required')
    if offset != len(raw):
        raise ValueError("truncated block")


def snapshots(raw, board, desk):
    if any(len(addr) != 6 or addr[0] & 1 or not any(addr) for addr in (board, desk)) or board == desk:
        raise ValueError("two distinct unicast endpoints required")
    prefix = desk + board + b"\x88\xb5" + MAGIC
    for frame in packets(raw):
        if len(frame) not in (len(prefix)+WIRE.size, len(prefix)+WIRE.size+4):
            continue
        if not frame.startswith(prefix):
            continue
        row = WIRE.unpack_from(frame, len(prefix))
        if row[0] < MAX_UPTIME and row[1] in (10, 100) and row[2] in (0, 1):
            yield dict(zip(FIELDS, row, strict=True))


def _checksum_ok(data):
    """Verify the IPv4 ones' complement sum, including the received checksum."""
    total = sum(n for n, in struct.iter_unpack("!H", data + bytes(len(data) & 1)))
    while total > 0xffff:
        total = (total & 0xffff) + (total >> 16)
    return total == 0xffff


def _message_type(options):
    # Main DHCP option area only. Never assume option 53 is first.
    pos = 0
    kind = None
    while pos < len(options):
        code = options[pos]
        pos += 1
        if code == 0:
            continue
        if code == 255:
            return kind
        if pos >= len(options):
            return None
        size = options[pos]
        pos += 1
        if pos + size > len(options):
            return None
        if code == 53:
            if size != 1 or kind is not None:
                return None
            kind = options[pos]
        pos += size
    return None


def lease_counts(raw, board):
    """Count one client's exchange on one port. Never output addresses, XIDs or payloads."""
    if len(board) != 6 or board[0] & 1 or not any(board):
        raise ValueError("unicast board address required")
    counts = dict.fromkeys(("discover", "offer", "request", "ack", "nak", "offer_after_discover",
                            "ack_after_request", "tagged_reply", "bad_reply", "truncated"), 0)
    discoveries, requests = set(), set()
    for frame in packets(raw, single_section=True):
        start = 14
        while start <= len(frame) and frame[start-2:start] in (b"\x81\x00", b"\x88\xa8"):
            start += 4
        if frame[start-2:start] != b"\x08\x00":
            continue
        ip = frame[start:]
        if len(ip) < 20 or ip[0] >> 4 != 4 or ip[9] != 17:
            continue
        ihl = (ip[0] & 15) * 4
        if ihl < 20 or int.from_bytes(ip[6:8], "big") & 0x3fff or len(ip) < ihl + 8 + 34:
            continue
        src, dst, size, check = struct.unpack_from("!4H", ip, ihl)
        udp = ip[ihl:ihl+size]
        boot = udp[8:]
        if boot[1:3] != b"\x01\x06" or boot[28:34] != board:
            continue
        reply = (src, dst, boot[0]) == (67, 68, 2)
        if reply:
            if frame[:6] not in (board, b"\xff" * 6):
                continue
            counts["tagged_reply"] += int(start != 14)
        elif (src, dst, boot[0]) != (68, 67, 1) or frame[6:12] != board:
            continue
        if len(udp) < size or len(boot) < 240:
            counts["truncated"] += 1
            continue
        if ihl + size != int.from_bytes(ip[2:4], "big") or boot[236:240] != b"\x63\x82\x53\x63":
            counts["bad_reply"] += int(reply)
            continue
        kind = _message_type(boot[240:])
        # Some adapters compute outbound checksums after capture. Check replies
        # only, applying the board's policy that rejects a missing UDP sum.
        if reply:
            pseudo = ip[12:20] + b"\x00\x11" + udp[4:6]
            if (kind is None or not check or not _checksum_ok(ip[:ihl])
                    or not _checksum_ok(pseudo + udp)):
                counts["bad_reply"] += 1
                continue
        xid = boot[4:8]
        if not reply and kind == 1:
            counts["discover"] += 1
            discoveries.add(xid)
        elif not reply and kind == 3:
            counts["request"] += 1
            requests.add(xid)
        elif reply and kind == 2:
            counts["offer"] += 1
            counts["offer_after_discover"] += int(xid in discoveries)
        elif reply and kind == 5:
            counts["ack"] += 1
            counts["ack_after_request"] += int(xid in requests)
        elif reply and kind == 6:
            counts["nak"] += 1
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dhcp", action="store_true", help="count DHCP for one board MAC from stdin")
    mode.add_argument("--sector", action="store_true", help="input is the single spent UTC sector")
    parser.add_argument("input", type=Path)
    args = parser.parse_args()
    try:
        if args.dhcp:
            addr = bytes.fromhex(sys.stdin.readline().strip().replace("-", "").replace(":", ""))
            counts = lease_counts(args.input.read_bytes(), addr)
            print("DHCP", " ".join(f"{k}={v}" for k, v in counts.items()))
            return
        if args.sector:
            rows, result = ethernet_snapshots(args.input.read_bytes())
            if result:
                print("Ethernet", " ".join(f"{k}={v}" for k, v in result.items()))
        else:
            board, desk = (bytes.fromhex(x.replace("-", "")) for x in sys.stdin.readline().split())
            rows = list(snapshots(args.input.read_bytes(), board, desk))
    except (OSError, ValueError, IndexError, struct.error):
        sys.exit("Invalid receiver or capture")
    print("Board snapshots", len(rows))
    for i, row in enumerate(rows):
        if args.sector or i in (0, len(rows)-1) or any(row[k] != rows[i-1][k] for k in
                ("speed", "full", "drops", "tx_udp", "header", "match", "bad_reply")):
            print(" ".join(f"{k}={v}" for k, v in row.items()))


if __name__ == "__main__":
    main()
