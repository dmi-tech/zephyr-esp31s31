# Embedded web firmware application

Board-owned HTTP/WebSocket component for the ESP32-S3 runtime.

- `include/dashboard/`: dashboard policy interface.
- `include/http/`: embedded HTTP application interface.
- `include/network/`: minimal read-only Wi-Fi status interface.
- `src/dashboard/`, `src/http/`: dashboard-only implementations.
- `linker/`: Zephyr HTTP resource linker sections.

Browser assets remain in `apps/web_browser/`; OTA and board integration remain
in their owning modules. The runtime adapter supplies only Wi-Fi scan/status;
this app cannot start SoftAP, connect a station, or read credentials. This
directory has no cross-board source dependency.
