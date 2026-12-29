"""Hand UTC to a verified direct-boot image over the already-open ROM port."""

import re
import struct
import subprocess
import time
import zlib


def utc_block(record, epoch):
    if len(record) < 4 or zlib.crc32(record[:-4]) != int.from_bytes(record[-4:], "big"):
        raise ValueError("Invalid profile integrity")
    if not 946684800 <= epoch < 4102444800:
        raise ValueError("PCF8563 year out of range")
    body = struct.pack("<4sII", b"UTC1", int.from_bytes(record[-4:], "big"), epoch)
    return body + struct.pack("<I", zlib.crc32(body))


def slot_address(build):
    """Read the region from the same generated tree as the target."""
    settings = set((build / ".config").read_text().splitlines())
    if (
        not {
            "CONFIG_DMIS31_USB_CLOCK=y",
            "CONFIG_SOC_ESP32S31_HPCORE=y",
        }
        <= settings
        or not ("CONFIG_DMIS31_TURN_AUDIO=y" in settings or {
            "CONFIG_DMIS31_ETHERNET_PROBE=y", "CONFIG_DMIS31_RX_SNAPSHOT=y",
            "CONFIG_DMIS31_LINK_CHECK=y", "CONFIG_DMIS31_DHCP_RETRY=y",
        } <= settings)
        or "CONFIG_BOOTLOADER_MCUBOOT=y" in settings
    ):
        raise ValueError("Direct-boot RTC handoff not enabled")
    header = (build / "include/generated/zephyr/devicetree_generated.h").read_text()
    label = re.search(
        r"^#define DT_N_NODELABEL_storage_partition\s+(\w+)$", header, re.MULTILINE
    )
    if not label:
        raise ValueError("Missing storage node")
    region = dict(
        re.findall(
            rf"^#define {label[1]}_REG_IDX_0_VAL_(ADDRESS|SIZE)\s+(\d+)\b",
            header,
            re.MULTILINE,
        )
    )
    offsets = dict(
        line.split("=", 1) for line in settings if line.startswith("CONFIG_")
    )
    profile = int(offsets["CONFIG_DMIS31_LAB_PROFILE_OFFSET"], 16)
    scratch = int(offsets["CONFIG_DMIS31_USB_CLOCK_OFFSET"], 16)
    size = int(region["SIZE"])
    base = int(region["ADDRESS"])
    if base % 4096 or scratch == profile or not scratch:
        raise ValueError("Unusable scratch sector")
    if any(
        offset % 4096 or not 0 <= offset <= size - 4096 for offset in (profile, scratch)
    ):
        raise ValueError("Sector outside storage")
    return base + profile, base + scratch


def check_reservation(build, record, verified):
    profile, scratch = slot_address(build)
    if (
        not 4 <= len(record) <= 4096
        or verified[profile : profile + len(record)] != record
    ):
        raise ValueError("Different pairing record")
    if verified[scratch : scratch + 4096] != b"\xff" * 4096:
        raise ValueError("Scratch sector is occupied")
    return scratch


def handoff(rom, build, record, verified):
    """Use the exact full image just verified on the same ROM connection."""
    from esptool import cmds

    if rom.CHIP_NAME != "ESP32-S31" or rom.secure_download_mode:
        raise ValueError("Unexpected ROM")
    if rom.get_secure_boot_enabled() or rom.get_flash_encryption_enabled():
        raise ValueError("Protected flash")
    settings = dict(
        line.split("=", 1)
        for line in (build / ".config").read_text().splitlines()
        if line.startswith("CONFIG_")
    )
    if len(verified) != int(settings["CONFIG_FLASH_SIZE"]) * 1024:
        raise ValueError("Expected the full verified flash image")
    app = (build / "zephyr.bin").read_bytes()
    start = rom.BOOTLOADER_FLASH_OFFSET
    if not app or verified[start : start + len(app)] != app:
        raise ValueError("Application differs from the verified build")
    if len(record) != 3384 or not record.startswith(b"S31P"):
        raise ValueError("Expected an S31P record")
    base = check_reservation(build, record, verified)
    if base < start + len(app):
        raise ValueError("Scratch overlaps executable flash")
    sync = subprocess.check_output(
        ["timedatectl", "show", "-p", "NTPSynchronized", "--value"], text=True
    )
    if sync.strip() != "yes":
        raise RuntimeError("Host clock not synchronized")
    block = utc_block(record, int(time.time())).ljust(4096, b"\xff")
    cmds.write_flash(rom, [(base, block)], compress=True)
    cmds.verify_flash(rom, [(base, block)])
    return base, block
