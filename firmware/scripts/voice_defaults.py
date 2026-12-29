"""Keep standalone host checks aligned with the Zephyr speech policy."""
import argparse
from pathlib import Path

from diagnostic_config import POLICY

HEADER = Path(__file__).resolve().parents[1] / "apps/device_runtime/include/voice/session/voice_defaults.g.h"


def render():
    lines = ["/* SPDX-License-Identifier: Apache-2.0 */",
             "/* Generated from Kconfig.policy by scripts/voice_defaults.py for native tests. */",
             "#pragma once"]
    lines.extend(f"#define {name} {default}" for name, (_, _, default) in POLICY.items()
                 if name.startswith("CONFIG_DMIS31_VAD_"))
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    if parser.parse_args().check:
        if HEADER.read_text() != render():
            raise SystemExit("Run python3 scripts/voice_defaults.py to sync the host policy")
    else:
        HEADER.write_text(render())
