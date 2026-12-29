#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the automatic S31 dialogue release through a private WSS peer and MCUboot."""

import asyncio
import hashlib
import ipaddress
import json
import logging
import os
import re
import secrets
import socket
import ssl
import struct
import time
from pathlib import Path
from tempfile import TemporaryDirectory

from run import (
    CATALOG,
    END,
    HERE,
    PRIMARY,
    ROOT,
    RUNTIME,
    SLOT,
    Simulation,
    bootloader,
    build,
    execute,
    require,
    validate,
)
from diagnostic_config import POLICY
from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed, WebSocketException

HOST = "localhost"
RATIO = 4  # Accelerate the native clock without changing the device policy.
UPDATE, VOICE = "dmi.update.v1", "may.opus.v1"


def tls(work):
    # The peer accepts loopback connections only. Its disposable CA and signing
    # key are unrelated to any production trust root or deployment grant.
    def openssl(*args):
        execute(["openssl", *args], work)

    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes"]
    openssl(
        "req",
        "-x509",
        *ec,
        "-days",
        "2",
        "-subj",
        "/CN=TestRoot",
        "-addext",
        "basicConstraints=critical,CA:TRUE",
        "-keyout",
        "ca.key",
        "-out",
        "ca.pem",
    )
    openssl("req", "-new", *ec, "-subj", f"/CN={HOST}", "-keyout", "peer.key", "-out", "peer.csr")
    (work / "extensions").write_text(
        f"subjectAltName=DNS:{HOST}\nbasicConstraints=critical,CA:FALSE\n"
        "keyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n"
    )
    openssl(
        "x509",
        "-req",
        "-in",
        "peer.csr",
        "-CA",
        "ca.pem",
        "-CAkey",
        "ca.key",
        "-CAcreateserial",
        "-days",
        "1",
        "-extfile",
        "extensions",
        "-out",
        "peer.pem",
    )
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(work / "peer.pem", work / "peer.key")
    return context, ssl.PEM_cert_to_DER_cert((work / "ca.pem").read_text())


def transport(sim, app):
    config = RUNTIME / "config"
    # Retain the real TLS policy. The simulator has no ESP FPU, PSRAM or DHCP.
    runtime = ("robot_tls.conf", "provisioned_host.conf")
    skip = (
        "CONFIG_FPU_SHARING=",
        "CONFIG_MBEDTLS_HEAP_CUSTOM_SECTION=",
        "CONFIG_MAIN_STACK_SIZE=",
        "CONFIG_DNS_",
        "CONFIG_NET_DHCP",
    )
    tls_conf = sim.work / "tls.conf"
    tls_lines = [
        line
        for name in runtime
        for line in (config / name).read_text().splitlines()
        if not line.startswith(skip)
    ]
    deadlines = ("CONFIG_DMIS31_UPDATE_SECONDS=", "CONFIG_DMIS31_UPDATE_PACKET_MS=")
    resolved = (app / ".config").read_text().splitlines()
    tls_lines.extend(line for line in resolved if line.startswith(deadlines))
    tls_conf.write_text("\n".join(tls_lines) + "\n")
    # This peer mocks the codec. Images before the configurable TX slab lack
    # its symbol. Keep the installed config intact, including OTA timings.
    policy = app / ".config"
    key = "CONFIG_DMIS31_SPEAKER_BLOCKS"
    if not any(line.startswith(key + "=") for line in resolved):
        policy = sim.work / "standby.config"
        settings = [line for line in resolved if line.startswith("CONFIG_DMIS31_")]
        settings.append(f"{key}={POLICY[key][2]}")
        policy.write_text("\n".join(settings) + "\n")
        print("Standby codec stub uses the current TX policy default")
    return build(
        sim.work,
        "standby",
        HERE,
        f"-DRECOVERY_PROFILE={sim.profile}",
        f"-DRECOVERY_VERSION_HEADER={app}/include/generated/zephyr/app_version.h",
        f"-DRECOVERY_DIALOGUE_CONFIG={policy}",
        f"-DDTC_OVERLAY_FILE={HERE}/geometry.overlay;{HERE}/standby.overlay",
        f"-DEXTRA_CONF_FILE={config}/robot_update.conf;{tls_conf};{HERE}/standby.conf",
    )


def install(sim, app, cfg, port, token, ca):
    from provision_dmis31 import encode

    header = (app / "include/generated/zephyr/devicetree_generated.h").read_text()
    label = re.search(r"^#define DT_N_NODELABEL_storage_partition\s+(\w+)$", header, re.MULTILINE)
    require(label, "missing storage partition")
    region = dict(
        re.findall(
            rf"^#define {label[1]}_REG_IDX_0_VAL_(ADDRESS|SIZE)\s+(\d+)\b", header, re.MULTILINE
        )
    )
    base, size = int(region["ADDRESS"]), int(region["SIZE"])
    offset = int(cfg["CONFIG_DMIS31_SIGNED_PROFILE_OFFSET"], 0)
    record = encode(
        {
            "port": port,
            "host": HOST,
            "network": "ethernet",
            "mode": 0,
            "idle": 1,
            "tint": 0,
            "style": 0,
            "voice": 0,
            "speed": 0,
            "language": 0,
            "activity": 0,
            "volume": 0,
            "subtitles": 128,
        },
        token.encode(),
        ca,
    )
    require(
        END <= base and base + size <= len(sim.fresh) and 0 <= offset <= size - len(record),
        "test record outside storage",
    )
    start = base + offset
    sim.fresh = sim.fresh[:start] + record + sim.fresh[start + len(record) :]
    sim.suffix = sim.fresh[END:]
    sim.flash.write_bytes(sim.fresh)


async def scenario(sim, app, binary):
    cfg = dict(
        line.split("=", 1)
        for line in (app / ".config").read_text().splitlines()
        if line.startswith("CONFIG_")
    )
    token = secrets.token_hex(32)
    scoped = hashlib.sha256(f"{UPDATE}|{HOST}|{sim.profile}|{token}".encode()).hexdigest()
    context, ca = tls(sim.work)
    events, errors = [], []
    epoch = 0

    async def handle(ws):
        try:
            req = ws.request
            if ws.subprotocol == UPDATE:
                require(events in ([], ["unchanged"]), "unexpected repeat or trial download")
                require(req.path == f"/v1/robots/{sim.profile}/update", "unexpected release")
                require(req.headers["Authorization"] == "Bearer " + scoped, "wrong release grant")
                require(req.headers["X-DMI-Image-Version"] == sim.old, "wrong boot version")
                if not events:
                    await ws.send(bytes(36))
                    events.append("unchanged")
                else:
                    await ws.send(struct.pack(">I", len(sim.next)) + hashlib.sha256(sim.next).digest())
                    for pos in range(0, len(sim.next), 1024):
                        await ws.send(sim.next[pos : pos + 1024])
                    events.append("sent")
            else:
                match = re.fullmatch(r"/v1/sessions/([0-9a-f]{32})/voice", req.path)
                require(ws.subprotocol == VOICE and match, "wrong voice handshake")
                require(req.headers["Authorization"] == "Bearer " + token, "wrong voice grant")
                sid = bytes.fromhex(match[1])
                await ws.send(struct.pack(">4s16sIII", b"R1\x01\x10", sid, epoch, 0, 0))
                events.append(f"hello-{epoch}")
            try:
                await ws.recv()
            except ConnectionClosed:
                return
            raise RuntimeError("muted client sent application data")
        except (RuntimeError, ValueError, KeyError, WebSocketException) as exc:
            errors.append(type(exc).__name__ + ": " + str(exc))

    async def client(expected, limit):
        env = dict(os.environ, SIM_TIME=str(int(time.time())))
        log = await asyncio.to_thread(
            execute,
            [binary, f"-flash={sim.flash}", "-rt", f"-rt-ratio={RATIO}", f"-stop_at={limit}"],
            sim.work,
            env,
            limit // RATIO + 15,
        )
        require([s for s in log.splitlines() if s.startswith("SIM ")] == [f"SIM {expected}"], log)
        flash = sim.flash.read_bytes()
        require(flash[:PRIMARY] == sim.prefix and flash[END:] == sim.suffix, "guard changed")
        require(not errors, str(errors))

    # The normal voice TLS preflight closes without sending an HTTP request.
    logger = logging.getLogger("standby")
    logger.propagate = False
    logger.addHandler(logging.NullHandler())
    addresses = socket.getaddrinfo(HOST, 0, socket.AF_INET, socket.SOCK_STREAM)
    require(
        addresses and all(ipaddress.ip_address(a[4][0]).is_loopback for a in addresses),
        "localhost must resolve to loopback",
    )
    async with serve(
        handle,
        "127.0.0.1",
        0,
        ssl=context,
        logger=logger,
        subprotocols=[UPDATE, VOICE],
        ping_interval=None,
        compression=None,
    ) as peer:
        install(sim, app, cfg, peer.sockets[0].getsockname()[1], token, ca)
        sim.run("boot", "boot " + sim.old)
        idle = int(cfg["CONFIG_DMIS31_UPDATE_IDLE_S"])
        trial = int(cfg["CONFIG_DMIS31_TRIAL_TIMEOUT_MS"]) // 1000
        retry = max(idle, int(cfg["CONFIG_DMIS31_UPDATE_POLL_S"]))
        await client("automatic", idle + retry + int(cfg["CONFIG_DMIS31_UPDATE_SECONDS"]) + 15)
        require(events == ["unchanged", "sent"], "expected a quiet retry and one update")
        pending = sim.flash.read_bytes()
        require(
            pending[PRIMARY + SLOT : PRIMARY + SLOT + len(sim.next)] == sim.next,
            "secondary image mismatch",
        )
        # The same pending image must revert on invalid HELLO and persist on success.
        for epoch in (0, 1):
            sim.flash.write_bytes(pending)
            sim.run("boot", "boot " + sim.new)
            sim.run("status", "state trial swap 4")
            before = len(events)
            await client("confirmed" if epoch else "unconfirmed", trial + 10)
            require(events[before:] and set(events[before:]) == {f"hello-{epoch}"}, "missing HELLO")
            sim.run("boot", "boot " + (sim.new if epoch else sim.old))
            sim.run("status", "state confirmed swap 1")
    require(not errors, str(errors))
    print(
        f"PASS {sim.profile} idle={idle}s retry={retry}s WSS={len(sim.next)} bytes, "
        "no input, no mic, zero epoch reverted, authorized trial confirmed"
    )


def main():
    os.umask(0o077)
    with TemporaryDirectory(prefix="dmis31-standby-") as temp:
        work = Path(temp)
        candidates = [
            e
            for e in validate(json.loads(CATALOG.read_bytes()))
            if e["target"] == "dmis31-ota"
            and "CONFIG_DMIS31_AUTO_UPDATE=y" in (ROOT / e["config"]).read_text().splitlines()
        ]
        require(candidates, "no automatic release profile")
        boot = bootloader(work)
        for entry in candidates:
            sim = Simulation(work, boot, entry)
            app = ROOT / entry["output"] / "device_runtime/zephyr"
            asyncio.run(scenario(sim, app, transport(sim, app)))


if __name__ == "__main__":
    main()
