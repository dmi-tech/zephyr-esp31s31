# ESP32-S3 local review remediation — 2026-09-24

Scope: board-owned runtime, dashboard, recovery, journal, transport and isolation
checks. This is not an audit of all upstream Zephyr/MCUboot sources.

| Finding | Current disposition |
| --- | --- |
| ESP-REV-001 | Not reproduced: `websocket_receive` requests capacity minus one and NUL-terminates. No invented OOB fix. Fragment/protocol hardening is separate. |
| ESP-REV-002 | Slot reuse requires a successful nonblocking join; creation and lifecycle metadata stay under the same mutex. Host model exercises 1,000 teardown/reconnect cycles using the actual worker and allocator functions. |
| ESP-REV-003 | Conflicting/invalid non-erased journal media returns `-EBADMSG` without erasing either copy. Only virgin record regions initialize automatically. Valid-anchor replacement and legacy-v4 migration guards remain. |
| ESP-REV-004 | ITS schema 2 atomically stores sequence, request ID, action, origin and target fingerprints. Startup reconciles reboot or the exact rollback target. Pending rollback survives dequeue/reset and blocks competing OTA admission. Polling/liveness continues when rollback execution fails. |
| ESP-REV-005 | Timeout setup failures close the client and release the TLS gate. The command reader has a 5-second overall receive budget, recomputes socket timeout, and checks elapsed time after receive. Listener timeout is checked; pinned Zephyr bounds TLS accept handshake separately via `CONFIG_NET_SOCKETS_TLS_CONNECT_TIMEOUT`. |
| ESP-REV-006 | Removed i.MX93 transport branches/backend and an additional STM32-only vault protection branch. ESP32 vault remains fail-closed because physical protection has no verified backend. |
| ESP-REV-007 | Content scan plus resolved compile source/include checks are part of the build wrapper before packaging. Tests reject hidden foreign code/private includes, escaping CMake imports, external compilation inputs, symlinks and empty scans. |
| ESP-REV-008 | Not applicable: the linked dashboard Wi-Fi adapter returns `unsupported`; it never scans or returns nearby SSIDs. |
| ESP-REV-009 | Deferred: no unrelated decomposition of `main.c`. |

## Persistence and compatibility

The wire command signature/context and anti-replay comparisons are unchanged.
The local ITS receipt moves from schema 1 to schema 2 at the same storage UID.
Migration verifies the complete legacy record and CRC and preserves the last
sequence/request ID. A failed write blocks further admissions until startup reloads the authoritative
receipt; this also covers an ambiguous error after the new receipt committed.
An older firmware that only understands schema 1 rejects schema 2 and disables
its recovery listener; it must not reset the replay floor. Consequently the
active and retained recovery images need this reader before claiming backward
recovery-listener compatibility. This is a one-way storage migration, not an
assertion that old signed images gain the new behavior automatically.

Pending rollback is accepted only for a currently valid journal-bound retained
image. Before execution both running and retained identities are checked again.
A boot into the exact stored target completes it; booting an unrelated image is
an error, not completion. Failed attempts retain the receipt, so a conflicting
OTA or another recovery command cannot replace it. Physical shell actions remain
local RAM-queued operations; the new durable contract applies to signed network
commands. A reset itself fulfills a pending reboot.

No automatic two-copy conflict reseed exists. Corrupt/conflicting media requires
an authenticated service procedure with appropriate power-loss protection; this
change does not invent an unverified factory reseed transaction. Existing
factory flashing must not be inferred to be power-cut certified.

## Verification and limits

The machine-readable evidence and HTML summary are generated under the workspace
`tests/reports/esp32s3-review-remediation.*`. Build artifacts use a temporary,
explicitly test-only RSA key and version 1.0.0. They are not a production release
and were not flashed or uploaded.

The journal regression injects failure after each of the five save operations
and at every partial-record write length. An unresolved conflict is rejected
before any erase/write, including when those operations are configured to fail.

Host regression harnesses compile actual production functions with bounded fakes;
they are not Zephyr scheduler, TLS stack, ITS/flash hardware or power-cut HIL.
The five-profile clean build checks actual app/bootloader configurations and
resolved compiler inputs. A build and sanitizer pass cannot prove OTA test-boot,
revert, flash endurance, power-loss safety or radio/TLS soak on physical hardware.

The 5-second receive deadline excludes accept/handshake, cryptographic verification,
storage and response transmission. Those use separate bounds; target measurement
of the total TLS-gate hold time remains necessary. General HTTP authentication or
fragmented-frame protocol redesign is outside this correction.

Build observations: `diagnostic-console` retains three pre-existing Kconfig
warnings for UART MCUmgr buffer/MTU assignments while that transport is disabled.
SPDX generation also warns that SDK include dependencies are omitted from its
SDK document. These are not hidden by a zero-warning claim.

## Physical preflight on 2026-09-24

The reviewed source passes the available host regressions (65 Python tests,
14 C host binaries, 18 browser unit tests), the browser production build, and
the five-profile firmware builds recorded in the workspace review report.
These checks do not certify a complete production release or a successful OTA.

Worker `worker-00` currently enumerates only ESP32-S3 MAC
`68:ee:8f:65:4a:70`. ROM security and flash-ID reads succeeded: 16 MiB flash,
8 MiB PSRAM, secure boot disabled, flash encryption disabled. A 16 MiB private
backup was read and verified before any flash write. The live flash has no
MCUboot image header at the configured primary offset `0x20000`, whereas the
retained and vault regions have MCUboot headers. Its image at offset zero
extends past the current boot partition limit `0x10000`. The board therefore
cannot be treated as running the reviewed OTA layout. Both registered ESP
executors reported `unavailable` in the latest health check.

The retained image key hash is `ee427463ed6c0151f6eead85790777cb44b135ac07e3f13422e9514ab3f6f9c8`.
The current local build's test-key hash is
`155a2e60e1cd9f799a07fe772048e2b7e4be6172bffa6ddd674914a30512a48f`.
They differ. The production signing input was located using the earlier
release build log and successfully verified the backed-up LKG and vault
images. Before HIL OTA, build all factory and OTA images with that key, restore
the matching MCUboot layout while preserving protected provisioning, and
confirm a fresh heartbeat. The second physical ESP must be identified
separately by its USB MAC. Neither OTA nor power-cut rollback has yet been
demonstrated on these boards.

`tests/reports/esp32s3-hil-preflight.json` is the machine-readable evidence.
The full-flash backup is owner-only under the operator's local state directory;
it must never be placed in a public report or release artifact.

The board's dashboard `1.0.0`, fresh MCUboot, factory LKG and maintenance
vault images were built with the validated production signing key. The factory
wrapper checked signatures and journal identities, then flashed exact MAC
`68:ee:8f:65:4a:70`. Read-back passed for bootloader, confirmed primary,
LKG, vault and both journals. The protected storage partition was not erased.
The wrapper now finishes verification with a watchdog reset: the native USB
Serial/JTAG hard reset had repeatedly left this board in ROM download mode.
The dashboard devicetree gives USB exclusively to MCUmgr and places the UART
console on UART0; the layout checker rejects a shared binding. Once the board
has booted and its USB port has settled, `mcumgr image list` succeeds and
reports active, confirmed `1.0.0` plus a bootable secondary `1.0.0`. The first
probe immediately after USB reset can still time out while the port changes.

The root cause of the missing heartbeat is now known. Diagnostic firmware
boots through MCUboot and reports `OTA startup failed at provisioning load:
-61`; no current-namespace Wi-Fi SSID/PSK, relay CA, artifact CA or command
key version was loaded. A private full-flash backup taken before any write
contains 19 obsolete `edgefleet/provision` settings, but no
`otafleet/provision` setting. The obsolete data also lacks the newer relay and
artifact CA tag fields. Copying it into the new namespace would not produce a
valid current identity. The factory flash preserved the original 1,560,576
storage bytes exactly (matching SHA-256 before and after), so this absence
predated the repair.

At the operator's request, a temporary signed maintenance image targeted all
19 old setting names for deletion and checked each resulting lookup. The
first-boot deletion count was not captured; a subsequent boot logged
`LEGACY_PROVISION_PURGE_OK removed=0`, confirming no targeted old setting
remains visible through the settings API. The protected storage partition changed by
1,510 bytes, while raw flash still contains obsolete record bytes because ZMS
uses tombstones. Physical erasure of the whole shared partition would also
remove other protected data; it was not performed. The one-time purge code and
settings shell were removed from the source, and dashboard `1.0.0` was
restored with all six flash read-back checks passing. The diagnostic profile
was rebuilt afterward; both its signed firmware file and packaged OTA file
were scanned and contain no `edgefleet/provision` literal. Its settings shell
is disabled again.

Both backend executors still report `unavailable`. Public Internet OTA cannot
start until approved per-device mTLS identity, Wi-Fi credential and current CA
and command-key inputs are provisioned. These inputs are not on `worker-00`.
The second physical ESP does not enumerate on the worker's USB bus. The
production-signed dashboard `1.0.1` candidate was retained in the operator's
private local state for the USB A/B test below.

## USB MCUmgr HIL result

On ESP #2, the rebuilt dashboard `1.0.0` answered `mcumgr image list` with
active/confirmed slot 0 and bootable LKG slot 1. A production-signed
`1.0.1` image (1,032,884 bytes; SHA-256
`15156281f2376f4df57969c93d46b0394d1fa2d14d8276b42351fac218193555`)
uploaded over native USB in 4m32s. MCUmgr identified it as bootable in slot 1
with image digest
`8a8c193bfb5fb88141d2db874a757c5040bb7d1794ea63f426ee0594cf22b502`.
The `image test` request marked it `pending`, and `mcumgr reset` returned
`Done`. Subsequent MCUmgr queries timed out, including after a watchdog reset.
The state transition to a running, confirmed `1.0.1` or an observed MCUboot
revert was **not** established. Both cloud executors remained `unavailable`.

Before factory restoration, raw slot headers showed `1.0.0` in slot 0 and
`1.0.1` in slot 1. The slot-0 `1.0.0` payload matched the signed build up to
its final 256 RSA signature bytes (TLV type `0x20`, offset `0xfc1b4`),
and `imgtool verify` accepted it with the
production public key. A raw whole-file digest mismatch at that time reflected
those changed signature bytes; RSA-PSS signatures can differ between signing
runs. These are not mutable MCUboot trailer bytes, and the difference was not
evidence of corrupted application code.
Direct MCUmgr `image test` also bypasses the product OTA transaction's durable
state and explicit rollback-journal arm in `main.c`, so this USB experiment is
not a certification of the public OTA recovery path.

The factory wrapper then restored dashboard `1.0.0`, LKG `1.0.0`, the
maintenance vault and both journals. All six read-back checks passed. The
final MCUmgr query again reported slot 0 active/confirmed and slot 1 bootable;
the cloud heartbeat was still absent because valid current provisioning is
missing. This HIL attempt is recorded as **inconclusive**, not OTA success.

The workspace coding-rule fast check now passes with zero findings after the
three formatting violations were corrected. The check report explicitly says
`production_readiness: NOT VERIFIED`; it cannot attest the untested physical
boot, Wi-Fi, OTA and power-cut paths.

### Follow-up: provisioning defects reproduced and repaired

On the same ESP #2, factory enrollment exposed two additional reproducible
failures. The completion reader opened the stable USB path before it had
re-enumerated after the watchdog reset; this raised `FileNotFoundError` and
triggered restoration. It now requires the exact port and retries open/read
failures within the original deadline, retaining the exact executor and nonce
checks (including colored Zephyr logs). Five mocked transport tests cover
reappearance, disconnect, stale completion, persistent absence, and device
failure.

After fixing that race, the board reported provisioning phase 50, error `-EIO`.
The built provisioner `.config` had ECDSA, P-256, and ECC key-pair import disabled,
although the renderer supplies a P-256 private scalar. Those capabilities are
now explicit in `apps/provisioner/prj.conf`, guarded by a compile-time assertion.
The import path logs only the PSA status, never key material. A clean rebuilt
provisioner then reported `OTAFLEET_PROVISIONING_COMPLETE` for ESP #2 with the
current run nonce. Seventeen provisioning host tests passed.

The original board backup contained authenticated Wi-Fi credentials and an RSA
client certificate with the retired `spiffe://edgefleet/...` URI. The Wi-Fi
credential was recovered privately for this same hardware identity. A dedicated
P-256 identity was issued by the current executor CA with the existing executor
UUID and `spiffe://otafleet/...` URI. Gateway mTLS and public artifact TLS
preflight passed. Registry identity and the direct-Wi-Fi route were reconciled
with optimistic versions; the route now references profile version 2 from the
verified signed live capability catalog. No Wi-Fi secret, private key, or
per-device identity was added to production source.

The public server imported signed dashboard `1.0.1`, upload
`d63a274e-86b0-45be-aa08-153f3d5f2a6c`. Import and provisioning completion alone
are not evidence of a committed OTA transaction; final network HIL is tracked
separately.

A subsequent RAM probe located the remaining network wait before association
(stage 7, link down, DHCP initial state), not in TLS. A diagnostic-console
scan saw `DanMayshop` on channel 11 at approximately -94 dBm; the recovered
configuration used `DanMayShop`. SSID comparison is case-sensitive. The operator
confirmed the lab network and password were unchanged. Correcting this is a
per-device network configuration change, not a hardcoded firmware fallback.

The first local Wi-Fi change (revision 1) did not obtain authenticated acceptance
within its trial window and later reported `reverted`. Inspection of the original
committed runtime Wi-Fi record independently confirmed `DanMayshop` and the same
PSK as the factory credential; an intermediate operator decoding error used an
incorrect 64-byte rather than 63-byte PSK field and was corrected before any
credential mutation. No password difference was established. The diagnostic
profile is being used with the exact recovered committed network configuration
to distinguish association failure from later network dependencies.

Final network diagnosis: the operator supplied the exact SSID and PSK; a private
comparison confirmed the recovered PSK matched. Reprovisioning with that exact
network completed. The diagnostic shell saw the AP on channel 11 at -95 dBm,
but both direct association and a second attempt with power-save disabled and
channel 11 selected returned `Connection timeout/3`; interface remained down.
This is not proof of defective hardware. Antenna/placement and AP association
policy need lab inspection. No public OTA command was admitted without a fresh
heartbeat. Dashboard restoration preserves the corrected provisioning.

Final readback after diagnostic cleanup: dashboard `1.0.0` is active/confirmed,
LKG `1.0.0` is bootable, and MCUmgr reports the stable exact `DanMayshop`
configuration. Both cloud executors remained unavailable at 15:31:54 UTC.
The HTML report is `tests/reports/esp32s3-provision-repair-20260924/report.html`
in the parent workspace. Provisioning tests: 17 PASS; coding rule check: PASS,
zero findings. Public OTA remains unexecuted because association failed.
