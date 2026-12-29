#!/usr/bin/env python3
"""DMIS31 uses the pinned upstream websocket ownership and timeout paths."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
PATCH_DIRECTORY = ROOT / "patches" / "zephyr"
ZEPHYR = ROOT.parent / "zephyr"
WEBSOCKET_SOURCE = "subsys/net/lib/websocket/websocket.c"


class OwnedWebSocketLifecyclePatchTests(unittest.TestCase):
    def test_ownership_is_not_a_nonblocking_io_mode(self):
        transport = (ROOT / "apps/device_runtime/src/network/voice_link.c").read_text()
        self.assertIn("if (ws >= 0) websocket_disconnect(ws);", transport)
        self.assertIn("if (tcp >= 0) zsock_close(tcp);", transport)
        self.assertIn("ws = tcp = -1;", transport)
        self.assertIn("ZSOCK_SO_SNDTIMEO", transport)
        self.assertNotIn("ZSOCK_MSG_DONTWAIT", transport)

    def test_pinned_patch_set_preserves_upstream_timeout_aware_send_path(self):
        self.assertTrue(ZEPHYR.is_dir(), f"missing pinned Zephyr checkout: {ZEPHYR}")

        with tempfile.TemporaryDirectory(prefix="esp32s3-zephyr-index-") as directory:
            index = Path(directory) / "index"
            environment = os.environ | {"GIT_INDEX_FILE": str(index)}

            subprocess.run(
                ["git", "-C", str(ZEPHYR), "read-tree", "HEAD"],
                check=True,
                env=environment,
            )
            for patch in sorted(PATCH_DIRECTORY.glob("*.patch")):
                command = ["git", "-C", str(ZEPHYR), "apply", "--cached"]
                subprocess.run(command + ["--check", str(patch)], check=True, env=environment)
                subprocess.run(command + [str(patch)], check=True, env=environment)

            subprocess.run(
                ["git", "-C", str(ZEPHYR), "diff", "--cached", "--check"],
                check=True,
                env=environment,
            )
            materialized = subprocess.run(
                ["git", "-C", str(ZEPHYR), "show", f":{WEBSOCKET_SOURCE}"],
                check=True,
                capture_output=True,
                text=True,
                env=environment,
            ).stdout

        start = materialized.index("static int websocket_prepare_and_send")
        end = materialized.index("int websocket_send_msg", start)
        function = materialized[start:end]
        self.assertIn("sendmsg_all(ctx->real_sock, &msg, sys_timepoint_calc(tout), &sent)", function)
        self.assertIn("ctx->tx_broken = 1", function)
        self.assertIn("if (ctx->tx_broken)", materialized)
        receive = materialized[materialized.index("int websocket_recv_msg("):].split("\n}")[0]
        self.assertNotIn("websocket_internal_disconnect(", receive)
        self.assertNotIn("owner_driven_close", function)
