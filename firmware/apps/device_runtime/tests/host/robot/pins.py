"""Compile otherwise identical pin guards with the discarded H1 wiring. No flashing."""
import json
import os
from pathlib import Path
import shlex
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[5]


def collision(profile, signal, value):
    build = ROOT / "build/dmis31" / profile
    db = json.loads((build / "compile_commands.json").read_bytes())
    row = next(unit for unit in db if unit["file"].endswith("/pin_guard.c"))
    cmd = shlex.split(row["command"])
    cmd = cmd[:cmd.index("-o")] + ["-fsyntax-only"]
    env = dict(os.environ, LC_ALL="C")
    subprocess.run([*cmd, row["file"]], cwd=row["directory"], env=env, check=True)
    with TemporaryDirectory() as temp:
        path = Path(temp) / "collision.c"
        path.write_text('#include <zephyr/devicetree.h>\n'
                        f'#ifndef {signal}\n#error wrong pin metadata\n#endif\n'
                        f'#undef {signal}\n#define {signal} {value}\n'
                        f'#include "{row["file"]}"\n')
        result = subprocess.run([*cmd, path], cwd=row["directory"], env=env,
                                capture_output=True, text=True)
        if not result.returncode or "duplicate case value" not in result.stderr:
            raise AssertionError(result.stderr)
    print("OK", profile, "rejected conflicting wiring")


collision("robot-mini", "DT_N_S_pin_controller_S_i2s0_robot_S_group1_P_pinmux_IDX_0",
          "I2S0_O_BCK_GPIO44")
collision("robot-qspi-touch", "DT_N_S_zephyr_user_P_spk_en_gpios_IDX_0_VAL_pin", 5)
