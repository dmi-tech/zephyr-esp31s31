#!/usr/bin/env python3
"""Audit the resolved Zephyr build products. Does not touch a device."""
import argparse
import json
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

from check_pinmap import DRIVERS, audit_driver_routes, audit_drivers
from firmware_catalog import CATALOG, ROOT, validate
from package_dmis31 import metadata


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def validate_image(build, row, key):
    app = build / "device_runtime/zephyr"
    boot = build / "mcuboot/zephyr"
    conf = set((boot / ".config").read_text().splitlines())
    for name in ("BOOT_SWAP_USING_MOVE", "BOOT_SIGNATURE_TYPE_RSA", "BOOT_VALIDATE_SLOT0"):
        require(f"CONFIG_{name}=y" in conf, name)
    require(0 < (boot / "zephyr.bin").stat().st_size <= 56 * 1024, "boot size")
    image = app / "zephyr.signed.bin"
    blob = image.read_bytes()
    meta = metadata(blob, row["id"])
    verify = ["imgtool", "verify", "-k", str(key)]
    subprocess.run([*verify, str(image)], check=True, stdout=subprocess.DEVNULL)
    with TemporaryDirectory() as tmp:
        bad = Path(tmp) / "damaged.bin"
        mutated = bytearray(blob)
        mutated[len(blob) // 2] ^= 1
        bad.write_bytes(mutated)
        result = subprocess.run([*verify, str(bad)], capture_output=True, check=False)
        require(result.returncode != 0, "signature check accepted modified payload")
    return f'{meta["bytes"]} bytes, signature valid, mutated payload rejected'


def check_diagnostics(build, app, dts):
    """Match the linked drivers to the source allowlist, not just Kconfig."""
    import re

    from elftools.elf.elffile import ELFFile

    require("zephyr,touch =" not in dts and "spk-en-gpios" not in dts, "input or amplifier")
    for index in (0, 1):
        node = dts.partition(f"i2s{index}: i2s@")[2].partition("};")[0]
        require('status = "disabled";' in node, "I2S devicetree")
    commands = json.loads((build / "compile_commands.json").read_bytes())
    runtime = ROOT / "apps/device_runtime/src"
    files = {Path(cmd["file"]).relative_to(runtime).as_posix()
             for cmd in commands if Path(cmd["file"]).is_relative_to(runtime)}
    require(files == {"application/board_diagnostics.c", "application/diagnostic_view.c",
                      "storage/robot_profile.c"}, "diagnostic source allowlist")

    with (app / "zephyr.elf").open("rb") as stream:
        symbols = {sym.name: sym["st_value"] for sym in
                   ELFFile(stream).get_section_by_name(".symtab").iter_symbols()
                   if sym.name and sym["st_shndx"] != "SHN_UNDEF"}
    for driver in ("i2s", "dmic", "audio_codec"):
        prefix = f"_{driver}_driver_api_list_"
        require(prefix + "start" in symbols and
                symbols[prefix + "start"] == symbols.get(prefix + "end"), driver)
    for name in ("diagnostic_view_update", "profile_valid", "flash_area_read", "pcf8563_get_time",
                 "mbedtls_x509_crt_parse_der", "net_if_ipv4_addr_add"):
        require(name in symbols, name)
    banned = re.compile(r"(^|_)(i2s|dmic|es8311|opus|voice|websocket|wake_word|"
                        r"link_prepare|flash_area_write|flash_area_erase)(_|$)")
    require(not any(banned.search(k) and "_driver_api_" not in k for k in symbols),
            "unexpected audio, voice or storage writer")
    require(b"S31-DIAG boot mic=off" in (app / "zephyr.bin").read_bytes(), "diagnostic banner")
    return "PC diagnostics, no linked audio drivers"


def check(row, key, inventory=None):
    build = ROOT / row["output"]
    ota = row["target"] == "dmis31-ota"
    profile = row["profile"].removesuffix("-ota")
    app = (build / "device_runtime" if ota else build) / "zephyr"
    conf = set((app / ".config").read_text().splitlines())
    dts = (app / "zephyr.dts").read_text()
    audit_driver_routes(app / "zephyr.dts", profile)
    linked = audit_drivers(app / "zephyr.elf", conf)
    if inventory is not None:
        inventory[row["id"]] = sorted(linked)

    def flag(name, value=True):
        require((f"CONFIG_{name}=y" in conf) == value, name)
    def node(value):
        require(value in dts, value)
    flag("SOC_ESP32S31_HPCORE")
    flag("BOOTLOADER_MCUBOOT", ota)
    turns = profile in ("robot-turns", "robot-dialogue")
    flag("DMIS31_TURN_AUDIO", turns)
    flag("DMIS31_MIC_RX_ONLY", profile == "robot-dialogue")
    flag("DMIS31_AUTO_UPDATE", profile == "robot-dialogue")
    flag("DMIS31_DISCOVERY_REFRESH", profile == "robot-dialogue")
    if profile == "robot-dialogue":
        require(ota, "direct dialogue build")
        for name in ("DMIS31_USB_CLOCK", "DMIS31_RX_TRACE", "DMIS31_RX_SNAPSHOT"):
            flag(name, False)
    if turns or profile == "board-ethernet":
        flag("DMIS31_LOCAL_WAKE_IDLE", False)
        for name in ("NET_DHCPV4", "NET_DHCPV4_OPTION_DNS_ADDRESS", "DNS_RESOLVER",
                     "NET_DHCPV4_DNS_SERVER_VIA_INTERFACE", "NET_INTERFACE_NAME",
                     "MBEDTLS_SSL_SERVER_NAME_INDICATION", "MBEDTLS_HAVE_TIME_DATE",
                     "MBEDTLS_X509_CRT_PARSE_C", "PSA_WANT_ECC_SECP_R1_384",
                     "PSA_WANT_ALG_SHA_384", "NET_SOCKETS_SOCKOPT_TLS"):
            flag(name)
        require("CONFIG_DNS_RESOLVER_MAX_NAME_LEN=128" in conf, "S31P hostname length")
        if turns:
            require("dmi-boot-talk = < 0x1 >;" in dts, "button control required")
    for reg in ("0x2000 0xe000", "0x20000 0x7c0000", "0x7e0000 0x7c0000", "0xfb0000 0x30000"):
        node(f"reg = < {reg} >;")
    require((app / "zephyr.bin").stat().st_size > 0, "empty binary")
    if profile == "board-ethernet":
        for name in ("ETH_ESP32", "NET_TCP", "NET_IPV4_ACD", "RTC_PCF8563",
                     "DMIS31_ETHERNET_PROBE", "TLS_CREDENTIALS", "NET_DHCPV4"):
            flag(name)
        for name in ("I2S", "AUDIO", "AUDIO_CODEC", "AUDIO_DMIC", "DMIC", "WIFI",
                     "DISPLAY", "LVGL", "INPUT", "SHELL", "HTTP_CLIENT", "WEBSOCKET_CLIENT",
                     "DMIS31_USB_TRACE", "DFU_TARGET", "BOOTLOADER_MCUBOOT", "LOG"):
            flag(name, False)
        require("zephyr,display =" not in dts and "spk-en-gpios" not in dts, "display or amp")
        require('CONFIG_DMIS31_LAB_IPV4=""' in conf, "DHCP only")
        commands = json.loads((build / "compile_commands.json").read_bytes())
        runtime = ROOT / "apps/device_runtime/src"
        files = {Path(cmd["file"]).relative_to(runtime).as_posix()
                 for cmd in commands if Path(cmd["file"]).is_relative_to(runtime)}
        expected = {"application/ethernet_probe.c"}
        armed = "CONFIG_DMIS31_RX_SNAPSHOT=y" in conf
        if armed:
            expected.update({"network/network_access.c", "network/voice_link.c", "network/rx_trace.c", "storage/robot_profile.c"})
            for name in ("DMIS31_USB_CLOCK", "DMIS31_LINK_CHECK", "DMIS31_DHCP_RETRY", "DMIS31_RX_TRACE"):
                flag(name)
        require(files == expected, "Ethernet source allowlist")
        return "PC Ethernet only, " + ("one-shot probe" if armed else "disarmed")
    if profile == "board-diagnostics":
        require(not ota, "diagnostics must never enter OTA")
        for name in ("I2S", "AUDIO", "AUDIO_CODEC", "AUDIO_DMIC", "DMIC", "WIFI", "SHELL",
                     "DMIS31_LOCAL_WAKE_IDLE", "NET_TCP", "NET_SOCKETS", "WEBSOCKET_CLIENT",
                     "INPUT", "INPUT_FT5336", "DFU_TARGET", "DISK_ACCESS", "LOG"):
            flag(name, False)
        for name in ("ST7796S", "LVGL", "ETH_ESP32", "NET_DHCPV4", "NET_IPV4_ACD", "FLASH_MAP",
                     "RTC_PCF8563", "MBEDTLS_X509_CRT_PARSE_C", "UART_CONSOLE"):
            flag(name)
        node("zephyr,display = &panel;")
        return check_diagnostics(build, app, dts)
    if profile.startswith("board-"):
        flag("I2S", False)
        flag("HWINFO" if profile == "board-check" else "ST7735R")
        node("zephyr,display = &st7735s;")
    else:
        qspi = profile.startswith("robot-qspi")
        wifi = profile == "robot-wifi"
        mini = profile == "robot-mini"
        edge = profile == "robot-edge"
        for name in ("DMIS31_FIELD_BUS", "CAN_ESP32_TWAIFD", "CAN_FD_MODE", "MODBUS_SERVER",
                     "MODBUS_SERIAL", "DMIS31_CAMERA_UART", "DMIS31_STORY_MODEL"):
            flag(name, edge)
        flag("MODBUS_FC08_DIAGNOSTIC", False)
        flag("MODBUS_ROLE_CLIENT", False)
        boot_talk = "dmi-boot-talk = < 0x1 >;" in dts
        touch = profile != "robot-qspi" and not mini and not boot_talk
        if boot_talk:
            require((not ota and profile in ("robot-companion", "robot-turns")) or (ota and turns), "unexpected BOOT button")
            require("zephyr,touch =" not in dts, "BOOT lab must not accept touch")
        display = "lcd43" if qspi else "st7735s" if mini else "panel"
        node(f"zephyr,display = &{display};")
        flag("ST7735R", mini)
        flag("LV_Z_POINTER_FROM_CHOSEN_TOUCH", touch)
        flag("INPUT_FT5336", touch)
        if qspi and touch:
            node("screen-height = < 0x10f >;")
        if profile == "robot-demo":
            for name in ("I2S", "AUDIO_CODEC", "ST7796S", "FLASH", "HWINFO"):
                flag(name)
            for name in ("NETWORKING", "SHELL"):
                flag(name, False)
            require((app / "zephyr.bin").stat().st_size <= 0xc2000, "demo exceeds lab area")
        elif profile != "robot-panel":
            for name in ("I2S", "LED_STRIP", "MBEDTLS_HAVE_TIME_DATE", "WEBSOCKET_CLIENT",
                         "NET_SOCKETS_SOCKOPT_TLS", "SOC_FAMILY_ESPRESSIF_SPIRAM_NET_ALLOC"):
                flag(name)
            flag("SHELL", False)
            flag("ETH_ESP32", not wifi)
            flag("WIFI", wifi)
            flag("ESP32_WIFI_STA_RECONNECT", wifi)
    if turns:
        from elftools.elf.elffile import ELFFile

        flag("AUDIO_CODEC_ES8311")
        flag("RTC_PCF8563")
        with (app / "zephyr.elf").open("rb") as stream:
            symbols = {sym.name for sym in ELFFile(stream).get_section_by_name(".symtab").iter_symbols()
                       if sym["st_shndx"] != "SHN_UNDEF"}
        for name in ("hw_mic_stream", "hw_spk_stream", "turn_stream_run", "link_open",
                     "ui_speech", "opus_encode"):
            require(name in symbols, name)
        require(not {"hw_duplex", "net_talk_init", "local_mic_gain"} & symbols,
                "unexpected duplex or legacy link")
        acceptance = "CONFIG_DMIS31_AUDIO_CHECK=y" in conf
        require(not acceptance or (ota and profile == "robot-dialogue"), "unsigned check")
        for entry in ("check_audio_arm", "check_audio_capture", "check_audio_receipt",
                      "check_audio_finish", "hw_check_echo"):
            require((entry in symbols) == acceptance, "audio check scope: " + entry)
        if ota:
            require("dmis31_update" in symbols, "missing update receiver")
            return validate_image(build, row, key)
        return "PC alternating audio, ES8311, WSS and Opus"
    return validate_image(build, row, key) if ota else "lab"


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    group = cli.add_mutually_exclusive_group(required=True)
    group.add_argument("--key", type=Path, help="audit all targets with a trusted MCUboot public key")
    group.add_argument("--diagnostics", action="store_true", help="audit the local no-mic image only")
    group.add_argument("--turns", action="store_true", help="audit the alternating audio profile")
    group.add_argument("--ethernet", action="store_true", help="audit isolated Ethernet test")
    cli.add_argument("--drivers", action="store_true", help="list drivers verified in each linked image")
    args = cli.parse_args()
    entries = validate(json.loads(CATALOG.read_bytes()))
    if args.diagnostics or args.turns or args.ethernet:
        selected = "robot-turns" if args.turns else "board-diagnostics"
        if args.ethernet:
            selected = "board-ethernet"
        entries = [row for row in entries if row["profile"] == selected]
        require(len(entries) == 1, "missing local target")
    inventory = {}
    for entry in entries:
        print(entry["id"], check(entry, args.key, inventory))
    if args.key:
        missing = set(json.loads(DRIVERS.read_bytes())) - set().union(*inventory.values())
        require(not missing, f"drivers not exercised by any image: {sorted(missing)}")
    if args.drivers:
        print(json.dumps(inventory, indent=2, sort_keys=True))
