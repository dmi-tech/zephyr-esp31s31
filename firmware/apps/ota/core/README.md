# OTA core

Owns the application-independent contract, persistent-state schema and Ed25519
wrapper. Public headers live directly in each module's `include/` directory;
no wire format, signing
behavior or persistent-state layout changed during extraction.

Zephyr compositions include `core.cmake` and call `otafleet_ota_core(app)`.
The factory provisioner calls `otafleet_ota_state(app)` instead. Host tests
compile these same sources directly. Crypto backends remain pinned by MCUboot.

## Zephyr integration

The sibling `transport/module.cmake` facade owns network transport and wire
integration. Provisioning, DNS and TLS are separate sibling modules under
`apps/ota/`; the core has no dependency on product applications.

This integration is not platform-independent: it retains the existing Kconfig
selection between MCU flash/recovery/watchdog and i.MX93 uplink/artifact-sink
interfaces. Each firmware composition supplies its platform implementations
and include paths. The portable `src/` core must not include platform headers.

## Watchdog and recovery policy

`watchdog.cmake` exposes `otafleet_ota_watchdog(app)` to both MCU runtime and
factory provisioning. `src/ota_watchdog_policy.c` owns the pure handoff policy;
`zephyr/ota_watchdog.c` adapts it to Zephyr's `watchdog0` alias. No board-name
branch, watchdog timeout, reset flag or handoff behavior changed.

`recovery.cmake` exposes `otafleet_ota_recovery_policy(app)`: parsing and
replay/time-window validation only. Recovery networking, execution and hardware
side effects remain in the MCU runtime. The core public recovery header
declares the integration contract; it does not relocate the executor.

The provisioner no longer includes private MCU-agent headers or sources.
Wi-Fi record definitions stay in the core because runtime and provisioning write the
same storage schema; runtime Wi-Fi implementation remains application-owned.

Run pure watchdog tests with `make -C apps/ota/core/tests/host test`. The MCU host
suite also compiles the same tests. Source-layout tests verify public header
dependencies and compile every public header without private app includes.

## Operator-selected versions

An authenticated operator-selected install permits upgrade, downgrade and
same-version reinstall. The signed source must match the durable installed
version. The `unreported` bootstrap source stays monotonic until Inventory has
a committed baseline. Version direction does not bypass signature/trusted key,
route, expiry, replay, hardware/data compatibility or health checks. Local
recovery still needs a failed candidate and the recorded distinct prior image;
its version may be higher, lower or equal to the candidate's version.

Existing images retain their old policy until replaced. Semantic version
flexibility does not lower hardware security counters or trust epochs.
