# DMIS31 device runtime

`include/voice/session/` and `src/voice/session/` implement the shared voice session.
The simulator, PCM and Opus clients and signed builds use the same frame encoding.
The R1 wire prefix stays at version 1 for provisioned devices. Session state, cancellation
and caption negotiation are independent of the board. Keep GPIO and audio drivers
outside this module. The host test pins the complete START frame for compatibility.

The catalog selects a profile, a board overlay and one entry point. Keep interfaces in `include/`, implementations in `src/`, assets in `assets/` and PC checks in `tests/host/robot/`.

| Entry point under `src/application/` | Use |
| --- | --- |
| `board_check.c` | Reset cause, flash addressability and a 256 KiB external RAM test |
| `board_diagnostics.c` | [Local ST7796S and Ethernet checks](../../docs/DMIS31.md#board-diagnostics), no audio or session |
| `board_lcd.c` | Onboard 160 × 80 color bars, no I2S |
| `robot_main.c` | Standalone panel and touch diagnostics |
| `robot_demo.c` | [ST7796S + ES8311 lab test](../../docs/DMIS31.md#offline-demo), animated expressions and playback without a network |
| `companion_main.c` | Companion, [button-controlled alternating audio](../../docs/DMIS31.md#robot-turns), lessons and signed update profiles |

`boards/dmi/dmis31` owns the BSP. `config/robot.cmake` selects a diagnostic or the production source list in `config/companion.cmake`. The inherited dashboard, raw WebSocket demo, camera and on-device story model are outside the companion link. The PC suites exercise selected portable algorithms independently.

Only the display loop touches LVGL. Audio receives two 10 ms blocks per frame. The network task owns WSS, codec, turn and cancellation state. An overrun stops the turn. The user must opt in again after revocation or a terminal failure. Boot starts muted. Release the button after 1.5 to less than 3 s to arm wake recognition. Hold the face or release the button after 3 to less than 5 s for the local learning menu. See [the lesson controls and optional edge adapter](../../docs/DMIS31.md). The normal conversation path sends no PCM until a private, authenticated Opus session has opened.

The [host codec bridge](tests/host/robot/asgi_peer.c) exposes the same PCM capture, endpoint detection, Opus and reply state machine to the ecosystem's isolated WSS tests. The host provides transport and generated speech. The [recovery suite](tests/host/robot/recovery/run.py) uses the pinned Zephyr and MCUboot on private, file-backed flash. Neither test uses a serial port.

The [session suite](tests/host/robot/session/run.py) runs the actual Zephyr
threads, input and playback queues, turn parser and voice detector on
`native_sim/native/64`. It replaces the display, audio peripherals and R1
transport with scripted peers. Use `python -B tests/host/robot/session/run.py`
from this directory in the west environment.

See the [hardware matrix and recovery constraints](../../docs/DMIS31.md).
