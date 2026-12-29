# DMIS31 · ESP32-S31 robot firmware

This Git checkout is the `firmware/` manifest repository of a private west workspace. Its only target is `dmis31/esp32s31/hpcore`. The original S3 layout and history are retained. The build catalog selects only S31 profiles. Do not run a build from a sibling workspace.

## Reproduce a build on Linux x86-64

Use Python 3.12.3, a host C compiler, libopus.so.0 and Zephyr SDK 1.0.1 with the GNU RISC-V toolchain. Place the SDK in `../tools/zephyr-sdk-1.0.1`. West, the Zephyr revision and Espressif HAL are pinned in [toolchain.lock](toolchain.lock) and [west.yml](west.yml). Bootstrap a new workspace only. Review local west edits before updating an existing checkout. `--wifi` also downloads and verifies the pinned Espressif radio blobs. Omit it for Ethernet only.

```bash
bash scripts/bootstrap_workspace.sh --wifi
source ../.venv/bin/activate
bash scripts/build_target.sh --check-firmwares
bash scripts/build_target.sh --list-firmwares
bash scripts/build_target.sh --firmware dmis31-board-check
# PC build of the no-microphone ST7796S / Ethernet diagnostic image.
bash scripts/build_target.sh --firmware dmis31-board-diagnostics
# Ethernet only. Disarmed build unless a private one-use configuration is supplied.
bash scripts/build_target.sh --firmware dmis31-board-ethernet
# Independent button-controlled ES8311 profile. Build only.
bash scripts/build_target.sh --firmware dmis31-robot-turns
# Offline 480x320 face and ES8311 speaker test. See docs/DMIS31.md for the optional greeting.
bash scripts/build_target.sh --firmware dmis31-robot-demo
python scripts/check_pinmap.py --zephyr-only
# Proposed onboard LCD + mic wiring, build only.
bash scripts/build_target.sh --firmware dmis31-robot-mini
python apps/device_runtime/tests/host/robot/run.py
python -B apps/device_runtime/tests/host/robot/session/run.py
python -m unittest discover -s tests/host
```

[Runtime](apps/device_runtime/README.md) · [Board variants and OTA](docs/DMIS31.md) · [Signed dialogue updates](docs/DMIS31.md#automatic-ota) · [Import map](docs/dmis31-import.json) · [Builder](scripts/build/README.md)

The build produces local files. It never uploads, pairs or flashes hardware. The quick lab images and MCUboot both use flash offset `0x2000`. Writing a lab image over MCUboot would destroy the installed boot path. Select a verified physical panel and partition map before preparing a hardware procedure.
