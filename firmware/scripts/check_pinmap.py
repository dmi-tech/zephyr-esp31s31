#!/usr/bin/env python3
"""Audit each resolved DMIS31 devicetree against the board wiring contract.

The optional Linux BSP comparison reads DMIS31_LINUX_DTS. No board required.
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

LINUX_DTS = Path(os.environ.get("DMIS31_LINUX_DTS", "esp32s31-dmis31.dts"))
PROJECT = Path(__file__).resolve().parent.parent
ZEPHYR = PROJECT.parent / "zephyr"
WIRING = PROJECT / "apps/device_runtime/boards/dmi/dmis31/wiring.json"
DRIVERS = WIRING.with_name("drivers.json")
sys.path.insert(0, str(ZEPHYR / "scripts/dts/python-devicetree/src"))


LINUX_KEYS = {  # Linux ESP_FUNC name -> function
    "UART1_TXD": "uart1 tx", "UART1_RXD": "uart1 rx", "UART2_TXD": "uart2 tx",
    "UART2_RXD": "uart2 rx", "I2C0_SDA": "i2c0 sda", "I2C0_SCL": "i2c0 scl",
    "TWAI0_TX": "twai0 tx", "TWAI0_RX": "twai0 rx", "RMT_OUT0": "rmt out0",
    "SPI2_D": "spim2 mosi", "SPI2_Q": "spim2 miso", "SPI2_CK": "spim2 sclk",
    "LEDC0_OUT0": "ledc ch0", "GMII_MDC": "smi mdc", "GMII_MDIO": "smi mdio",
}


def match_drivers(config, functions, drivers):
    linked = set()
    for name, function in drivers.items():
        selected = f"CONFIG_{name}=y" in config
        if selected != (function in functions):
            raise ValueError(f"CONFIG_{name} disagrees with linked {function}")
        if selected:
            linked.add(name)
    return linked


def audit_drivers(path, config):
    from elftools.elf.elffile import ELFFile

    with path.open("rb") as stream:
        symbols = ELFFile(stream).get_section_by_name(".symtab")
        if symbols is None:
            raise ValueError(f"{path.name} must contain a symbol table")
        functions = {s.name for s in symbols.iter_symbols()
                     if s["st_shndx"] != "SHN_UNDEF" and s["st_info"]["type"] == "STT_FUNC"}
    return match_drivers(config, functions, json.loads(DRIVERS.read_bytes()))


def routes(features):
    spec = json.loads(WIRING.read_bytes())
    result = spec["base"]
    for feature in features:
        for kind, entries in spec["features"][feature].items():
            for name, setting in entries.items():
                if setting is None:
                    del result[kind][name]
                else:
                    result[kind][name] = setting
    return result


def enabled(node):
    while node is not None:
        if "status" in node.props and node.props["status"].to_string() != "okay":
            return False
        node = node.parent
    return True


def verify_mux(signals, actual):
    # Use the pinned Zephyr definitions to compare the signal and direction
    # as well as the pad. An RX/TX swap can preserve the set of GPIOs.
    lines = ["#define BIT(n) (1U << (n))",
             "#include <zephyr/dt-bindings/pinctrl/esp32s31-pinctrl.h>"]
    if actual.keys() != signals.keys():
        raise ValueError(f"unexpected pinctrl controllers: {actual.keys() ^ signals.keys()}")
    for device, names in signals.items():
        if len(names) != len(actual[device]):
            raise ValueError(f"{device} pinmux size")
        for name, cell in zip(names, actual[device]):
            match = re.fullmatch(r"([A-Z0-9_]+)_GPIO([0-9]+)", name)
            if not match or int(match[2]) > 63:
                raise ValueError(f"invalid pinmux name {name}")
            signal, gpio = match.groups()
            # QSPI drives and samples the same data lanes.
            if signal in {"FSPID", "FSPIQ", "FSPIWP", "FSPIHD"}:
                name = f"ESP32_PINMUX({gpio}, ESP_{signal}_IN, ESP_{signal}_OUT)"
            lines.append(f'_Static_assert(({name}) == {cell}U, "{name}");')
    probe = subprocess.run(["cc", "-std=c11", "-fsyntax-only", "-I", str(ZEPHYR / "include"),
                            "-x", "c", "-"], input="\n".join(lines), text=True, capture_output=True)
    if probe.returncode:
        raise ValueError(f"pinmux mismatch: {probe.stderr.strip()}")


def audit_driver_routes(path, profile):
    from devicetree import dtlib

    tree = dtlib.DT(str(path))
    labels = tree.label2node
    features = []
    if profile == "robot-wifi":
        features.append("wifi")
    if profile == "board-diagnostics" or profile.startswith("robot-"):
        features.append("panel")
    if profile.startswith("robot-"):
        features.append("amplifier")
        if profile != "robot-panel":
            features.append("audio")
        user = tree.get_node("/zephyr,user")
        if "dmi-boot-talk" in user.props and user.props["dmi-boot-talk"].to_num():
            features.append("button")
        elif profile not in {"robot-qspi", "robot-mini"}:
            features.append("touch")
        if profile in {"robot-mini", "robot-edge"}:
            features.append(profile.removeprefix("robot-"))
        if profile.startswith("robot-qspi"):
            features.append("qspi")
        if profile == "robot-qspi-touch":
            features.append("qspi-touch")
    expected = routes(features)
    if "eth" in expected["mux"]:
        eth = labels["eth"].props
        if (eth["phy-handle"].to_node() is not labels["phy"] or
                eth["phy-connection-type"].to_string() != "rmii" or "ref-clk-output-gpios" in eth):
            raise ValueError("expected RMII with external reference clock and board PHY")
    for device, (bus, addr) in expected["bus"].items():
        node = labels.get(device)
        if (not node or not enabled(node) or node.parent is not labels[bus] or
                (addr is not None and node.props["reg"].to_num() != addr)):
            raise ValueError(f"{device}: expected {bus}, address {addr}")
    for link, (bus, channel) in expected["connections"].items():
        name, key = link.split(".")
        node = labels[name]
        cells = dtlib.to_nums(node.props[key].value)
        if (not enabled(node) or not enabled(labels[bus]) or tree.phandle2node[cells[0]] is not labels[bus]
                or (channel is not None and cells[1:2] != [channel])):
            raise ValueError(f"{link}: expected {bus}, channel {channel}")

    owners, mux, pins = {}, {}, {}

    def claim(pin, name):
        if pin in owners:
            raise ValueError(f"GPIO{pin} conflict: {owners[pin]} and {name}")
        owners[pin] = name

    for node in tree.node_iter():
        if not enabled(node):
            continue
        name = next((label for label in node.labels if label in expected["mux"]), node.path)
        if "pinctrl-0" in node.props:
            groups = node.props["pinctrl-0"].to_node().nodes
            mux[name] = [cell for group in groups.values() for cell in group.props["pinmux"].to_nums()]
            for cell in mux[name]:
                claim(cell & 0x3f, name)  # ESP32_PIN_NUM_MASK
        for key, prop in node.props.items():
            if key != "gpios" and not key.endswith("-gpios"):
                continue
            resource = (node.labels or [node.path])[0] + "." + key
            bank, offset, flags = dtlib.to_nums(prop.value)
            controller = tree.phandle2node[bank]
            if not enabled(controller) or offset >= 32:
                raise ValueError(f"invalid GPIO for {resource}")
            gpio = [labels["gpio0"], labels["gpio1"]].index(controller) * 32 + offset
            claim(gpio, resource)
            pins[resource] = [gpio, flags]
    for key in sorted(pins.keys() | expected["pins"].keys()):
        if pins.get(key) != expected["pins"].get(key):
            raise ValueError(f"{key}: expected {expected['pins'].get(key)}, got {pins.get(key)}")
    verify_mux(expected["mux"], mux)
    return len(owners)


def check_linux():
    linux, gmac = {}, set()
    for gpio, func in re.findall(r"ESP_PINMUX\((\d+),\s*ESP_FUNC_S31_(\w+?)_ID\)", LINUX_DTS.read_text()):
        if func in LINUX_KEYS:
            linux[LINUX_KEYS[func]] = int(gpio)
        elif func == "GMAC":
            gmac.add(int(gpio))
    for devices in routes([])["mux"].values():
        for signal in devices:
            name, gpio = signal.lower().replace("_", " ").split(" gpio")
            if name.startswith("rmii "):
                if int(gpio) not in gmac:
                    raise ValueError(f"Linux GMAC missing {signal}")
            elif name in LINUX_KEYS.values() and linux.get(name) != int(gpio):
                raise ValueError(f"Linux pinmux mismatch: {signal}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="?", default=PROJECT / "build/dmis31/board-check")
    parser.add_argument("--zephyr-only", action="store_true")
    args = parser.parse_args()
    try:
        count = audit_driver_routes(args.build / "zephyr/zephyr.dts", "board-check")
        if not args.zephyr_only:
            check_linux()
    except (KeyError, OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f"[PASS] pinmap, {count} unique signals")


if __name__ == "__main__":
    main()
