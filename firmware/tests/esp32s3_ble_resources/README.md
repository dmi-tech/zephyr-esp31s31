# ESP32-S3 BLE resource probe — never flash/publish

This optional build-only Zephyr module retains Bluetooth controller/host/GATT
and reserves 24 KiB for a future credential-storage worker. It does not implement
Wi-Fi provisioning or advertise. All GATT reads are rejected. It must remain
outside the release board/profile matrix; no packaging/import is performed.

Use the canonical base-ota sysbuild inputs with an isolated output directory,
append `probe.conf` to `device_runtime_EXTRA_CONF_FILE`, and add this module
to `device_runtime_EXTRA_ZEPHYR_MODULES`. Keep the established external
signing authority and pinned toolchain. Do not modify the existing release
output directory or copy a probe image over a release artifact.

The sole production-memory hypothesis is the existing
`MBEDTLS_HEAP_CUSTOM_SECTION` ESP linker support: the unchanged TLS heap may be
placed in PSRAM. No stack is reduced. Inspect map addresses for TLS, kernel
heap, main/MCUmgr/recovery stacks and flash streaming buffers after linking.

Success would only establish a link-time resource estimate. Secure bootstrap,
pairing policy, window/rate limiting, real provisioning code, PSRAM init-failure
handling, cache-disabled flash safety, runtime high-water marks, Android/iPhone
clients and physical tests remain required. Never flash this probe to obtain
those tests by accident.
