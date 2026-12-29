#!/usr/bin/env python3
"""Validate private direct-boot overrides before invoking the Zephyr builder."""

import re
import sys
from ipaddress import IPv4Address, IPv4Network
from pathlib import Path

USB_CLOCK = "CONFIG_DMIS31_USB_CLOCK"
CLOCK_OFFSET = "CONFIG_DMIS31_USB_CLOCK_OFFSET"
COUNTERS = "CONFIG_DMIS31_LAB_COUNTERS_UNTIL"
LINK_CHECK = "CONFIG_DMIS31_LINK_CHECK"
RETRY_10M = "CONFIG_DMIS31_LINK_RETRY_10M"
DHCP_RETRY = "CONFIG_DMIS31_DHCP_RETRY"
USB_TRACE = "CONFIG_DMIS31_USB_TRACE"
RX_PEER = "CONFIG_DMIS31_RX_PEER"
RX_TRACE = "CONFIG_DMIS31_RX_TRACE"
RX_SNAPSHOT = "CONFIG_DMIS31_RX_SNAPSHOT"
RMII = "CONFIG_DMIS31_RMII_RECOVERY"
SW_CHECK = "CONFIG_DMIS31_RX_SW_CHECKSUM"


LABEL = "CONFIG_DMIS31_STATUS_LABEL"
TOGGLES = (USB_CLOCK, LINK_CHECK, RETRY_10M, DHCP_RETRY, USB_TRACE, RX_SNAPSHOT, SW_CHECK, RMII)


def policy_ranges():
    """Use the same numeric ranges as the firmware, never arbitrary Kconfig keys."""
    policy = Path(__file__).resolve().parents[1] / "apps/device_runtime/config/Kconfig.policy"
    return {"CONFIG_" + k: (int(low), int(high), int(default)) for k, low, high, default in re.findall(
        r'^config (DMIS31_\w+)\n +int "[^"]+"\n +range (\d+) (\d+)\n +default (\d+)$',
        policy.read_text(encoding="utf-8"), re.M)}


POLICY = policy_ranges()


def check_panel_clock(value):
    """The physical panel overlay owns the supported bus clock ceiling."""
    overlay = Path(__file__).resolve().parents[1] / "apps/device_runtime/boards/st7796s.overlay"
    limits = re.findall(r"mipi-max-frequency\s*=\s*<(\d+)>", overlay.read_text(encoding="utf-8"))
    if len(limits) != 1 or not re.fullmatch(r"[1-9][0-9]{6,7}", value) or int(value) > int(limits[0]):
        raise ValueError


def check_extra(text, profile="board-diagnostics"):
    if profile == "board-ethernet":
        requested = check_extra(text, "robot-turns")
        allowed = {LABEL, USB_CLOCK, CLOCK_OFFSET, LINK_CHECK, RETRY_10M, DHCP_RETRY, RX_SNAPSHOT, SW_CHECK,
                   "CONFIG_DMIS31_LAB_PROFILE_OFFSET", "CONFIG_DMIS31_LAB_IPV4"}
        allowed.update(k for k in POLICY if k.startswith(("CONFIG_DMIS31_LAN_", "CONFIG_DMIS31_SNAP_",
                                                          "CONFIG_DMIS31_RX_", "CONFIG_DMIS31_HANDSHAKE_")))
        if RX_SNAPSHOT not in requested or requested.keys() - allowed:
            raise ValueError
        return requested
    if profile not in ("board-diagnostics", "robot-turns"):
        raise ValueError
    seen = {}
    for line in text.splitlines():
        name, separator, value = line.partition("=")
        if not separator or name in seen:
            raise ValueError
        seen[name] = value
        if name in POLICY and profile == "robot-turns":
            low, high, _ = POLICY[name]
            if not re.fullmatch(r"0|[1-9][0-9]*", value) or not low <= int(value) <= high:
                raise ValueError
        elif name == "CONFIG_DMIS31_LAB_PROFILE_OFFSET":
            if not re.fullmatch("0x[0-9A-Fa-f]{1,8}", value) or int(value, 16) % 4096:
                raise ValueError
        elif name == "CONFIG_DMIS31_LAB_IPV4":
            if value == '""':
                continue
            if not re.fullmatch('"[0-9.]+"', value):
                raise ValueError
            address = IPv4Address(value[1:-1])
            ranges = ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")
            if address.packed[-1] in (0, 255) or not any(
                address in IPv4Network(block) for block in ranges
            ):
                raise ValueError
        elif name == LABEL and profile == "robot-turns":
            if not re.fullmatch(r'"[A-Za-z0-9_-]{1,10}"', value):
                raise ValueError
        elif name in TOGGLES and profile == "robot-turns":
            if value != "y":
                raise ValueError
        elif name == RX_PEER and profile == "robot-turns":
            if not re.fullmatch(r'"[0-9a-fA-F][02468aAcCeE][0-9a-fA-F]{10}"', value) or not int(value[1:-1], 16):
                raise ValueError
        elif name == CLOCK_OFFSET and profile == "robot-turns":
            if not re.fullmatch("0x[0-9A-Fa-f]{1,8}", value) or int(value, 16) % 4096:
                raise ValueError
        elif name == COUNTERS and profile == "robot-turns":
            if not re.fullmatch("[1-9][0-9]{9}", value) or int(value) > 2147483647:
                raise ValueError
        else:
            raise ValueError
    if (USB_CLOCK in seen) != (CLOCK_OFFSET in seen):
        raise ValueError
    if CLOCK_OFFSET in seen and int(seen[CLOCK_OFFSET], 16) in (
        0,
        int(seen.get("CONFIG_DMIS31_LAB_PROFILE_OFFSET", "0"), 16),
    ):
        raise ValueError
    if COUNTERS in seen and (
        USB_CLOCK not in seen or seen.get("CONFIG_DMIS31_LAB_IPV4", '""') == '""'
    ):
        raise ValueError
    if COUNTERS not in seen and any(k.startswith("CONFIG_DMIS31_COUNTER_") for k in seen):
        raise ValueError
    if LINK_CHECK in seen and (USB_CLOCK not in seen or COUNTERS in seen):
        raise ValueError
    if RX_SNAPSHOT in seen and (RX_PEER in seen or USB_TRACE in seen):
        raise ValueError
    if (USB_TRACE in seen or RX_PEER in seen or RX_SNAPSHOT in seen or SW_CHECK in seen) and DHCP_RETRY not in seen:
        raise ValueError
    if (RETRY_10M in seen or DHCP_RETRY in seen) and (
        LINK_CHECK not in seen or seen.get("CONFIG_DMIS31_LAB_IPV4", '""') != '""'
    ):
        raise ValueError
    if RMII in seen and (RETRY_10M not in seen or DHCP_RETRY not in seen or
                         RX_PEER in seen or RX_SNAPSHOT in seen):
        raise ValueError
    if RMII not in seen and any(k.startswith("CONFIG_DMIS31_RMII_") for k in seen):
        raise ValueError
    def setting(suffix):
        key = "CONFIG_DMIS31_" + suffix
        return int(seen.get(key, POLICY[key][2]))

    if (setting("LESSON_HOLD_MS") >= setting("EXTENDED_HOLD_MS")
            or setting("FIRST_RETRY_MS") > setting("MAX_RETRY_MS")
            or setting("CANCEL_POLL_MS") > setting("CANCEL_MS")):
        raise ValueError("Inconsistent timing policy")
    if not seen:
        raise ValueError
    return seen


def check_resolved(text, overrides):
    """Catch stale CMake settings and Kconfig assignments ignored due to dependencies."""
    actual = dict(
        line.split("=", 1) for line in text.splitlines() if line.startswith("CONFIG_")
    )
    if any(actual.get(name) != overrides[name] for name in (POLICY.keys() | {LABEL}) & overrides.keys()):
        raise ValueError
    address = "CONFIG_DMIS31_LAB_IPV4"
    offset = "CONFIG_DMIS31_LAB_PROFILE_OFFSET"
    if int(actual[offset], 16) != int(overrides.get(offset, "0"), 16):
        raise ValueError
    selected = overrides.get(address, '""')
    if actual.get(address, '""') != selected:
        raise ValueError
    if selected != '""' and actual.get("CONFIG_NET_IPV4_ACD") != "y":
        raise ValueError
    if any(actual.get(key, "n") != overrides.get(key, "n") for key in TOGGLES):
        raise ValueError
    if (actual.get("CONFIG_NET_DHCPV4_DNS_SERVER_VIA_INTERFACE") == "y"
            and actual.get("CONFIG_NET_INTERFACE_NAME") != "y"):
        raise ValueError("DHCP DNS binding requires interface names")
    if RMII in overrides and any(actual.get("CONFIG_" + key) != "y"
                                 for key in ("SOC_SERIES_ESP32S31", "ETH_ESP32", "PHY_GENERIC_MII")):
        raise ValueError
    if SW_CHECK in overrides and (
        actual.get("CONFIG_NET_TCP_CHECKSUM") != "y" or
        actual.get("CONFIG_NET_CHECKSUM_OFFLOAD") == "y" or
        actual.get("CONFIG_ETH_ESP32") != "y"
    ):
        raise ValueError
    if actual.get(RX_PEER, '""') != overrides.get(RX_PEER, '""'):
        raise ValueError
    rx = RX_PEER in overrides or RX_SNAPSHOT in overrides
    if actual.get(RX_TRACE, "n") != ("y" if rx else "n"):
        raise ValueError
    if (rx or USB_TRACE in overrides) and any(
        actual.get("CONFIG_" + flag) == "y" for flag in
        ("SHELL", "UART_MCUMGR", "BOOTLOADER_MCUBOOT", "DMIS31_LOCAL_WAKE_IDLE")
    ):
        raise ValueError
    if rx and actual.get("CONFIG_NET_STATISTICS_IPV4") != "y":
        raise ValueError
    if USB_TRACE in overrides and any(
        actual.get("CONFIG_" + flag) != "y" for flag in
        ("CDC_ACM_SERIAL_INITIALIZE_AT_BOOT", "UART_LINE_CTRL", "USBD_CDC_ACM_CLASS")
    ):
        raise ValueError
    if DHCP_RETRY in overrides and (
        actual.get("CONFIG_NET_DHCPV4_ACCEPT_UNICAST") != "y"
        or actual.get("CONFIG_NET_STATISTICS_PER_INTERFACE") != "y"
        or actual.get("CONFIG_NET_STATISTICS_UDP") != "y"
        or actual.get("CONFIG_NET_UDP_CHECKSUM") != "y"
        or actual.get("CONFIG_NET_UDP_MISSING_CHECKSUM") == "y"
    ):
        raise ValueError
    if int(actual.get(CLOCK_OFFSET, "0"), 16) != int(
        overrides.get(CLOCK_OFFSET, "0"), 16
    ):
        raise ValueError
    if actual.get(COUNTERS, "0") != overrides.get(COUNTERS, "0"):
        raise ValueError


if __name__ == "__main__":
    try:
        if sys.argv[1] == "--panel-hz":
            check_panel_clock(sys.argv[2])
        elif sys.argv[1] == "--resolved":
            _, _, resolved, profile, path = sys.argv
            requested = (
                check_extra(Path(path).read_text(encoding="ascii"), profile)
                if path
                else {}
            )
            check_resolved(Path(resolved).read_text(encoding="utf-8"), requested)
        else:
            check_extra(Path(sys.argv[1]).read_text(encoding="ascii"), *sys.argv[2:])
    except (ValueError, OSError, IndexError, KeyError, TypeError):
        sys.exit(
            "Invalid direct-boot override. Check profile, address, offset and idle time."
        )
