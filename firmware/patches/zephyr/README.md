# DMIS31 Zephyr patches

`scripts/bootstrap_workspace.sh` applies every patch here in lexical order with
`git apply`; `scripts/check_environment.sh` fails if one is not applied.

- `0011-mii-refresh-initial-discovery.patch` serializes the optional
  [pre-lease restart](../../docs/DMIS31.md#discovery-refresh) with the MII
  monitor. It preserves the advertised modes and rechecks eligibility
  immediately before requesting negotiation.
- `0010-esp32-rmii-rx-recovery.patch` defers RX until the negotiated mode is
  configured and provides an opt-in, locked PHY callback and aggregate
  descriptor counts. Every bad frame still takes the discard path.
  See [CRC-only recovery](../../docs/DMIS31.md#rx-guard).
- `0009-dhcpv4-restart-interrupted-acquisition.patch` refines 0005.
  Alternate delivery for DISCOVER and selecting REQUEST. Restart an
  interrupted acquisition after carrier returns. The bounded retry counter
  starts a fresh exchange at saturation.
- Patches intentionally overlap. The [build check](../../scripts/check_patch_stack.py)
  replays them in order from pinned sources into a temporary directory
  and compares every affected file with the working dependency. Bootstrap
  resumes an exact prefix after an interrupted run. Unknown edits stop the
  operation before it writes to that dependency. Normal checks never apply
  patches to the workspace.

- `0008-esp32-software-rx-checksums.patch` is an opt-in comparison for
  direct Ethernet builds. The ESP HAL enables pre-DMA IP checksum error drops.
  With `DMIS31_RX_SW_CHECKSUM` the Zephyr stack checks IPv4, UDP and TCP.
  The build refuses checksum offload, unchecked TCP or UDP, or accepting UDP
  without a checksum. Ethernet FCS rejection stays in place. Compare with the
  [same firmware without the option](../../docs/DMIS31.md#turns-internet).
- `0007-esp32-observe-rx-descriptors.patch` adds an opt-in DMIS31 RX
  descriptor observer. During a limited measurement the MAC may forward
  faulty frames to DMA for counting. The driver's ErrSummary rejection
  stays in place. See [local diagnostics](../../docs/DMIS31.md#rx-trace).
- `0006-dhcpv4-observe-and-pad.patch` is gated on `DMIS31_DHCP_RETRY`.
  Preserve the first DISCOVER. Pad subsequent discoveries and the
  selecting client's REQUEST to a minimum BOOTP payload of 300 bytes
  before finalizing UDP. Cap the exponential shift before evaluating
  it, and saturate the attempt counter instead of wrapping to zero.
  The two read-only hooks count a candidate reply at L2 and a matching
  transaction in the client. See [interpreting counters](../../docs/DMIS31.md#turns-internet).

- `0005-dhcpv4-broadcast-retry.patch` changes the broadcast bit only in
  builds that opt into `DMIS31_DHCP_RETRY`. The first DISCOVER keeps the
  standard setting. Apply 0009 for the final delivery policy. Both unicast and broadcast replies remain
  acceptable. Keep renewal, rebinding and UDP checksum checks unchanged.
  The host test compiles the flag assignment with the option on and off.

- `0004-phy-mii-recover-negotiation.patch` confirms a latched carrier loss,
  retains a pending refresh until auto-negotiation succeeds and re-reads
  partner abilities even after a short outage. A change of speed or duplex
  must call the MAC driver. Identical results must preserve the lease.
  Run `python -B -m unittest discover -s tests -p test_phy_recovery.py` on
  each Zephyr update. It compiles the patched poller with simulated MDIO.

  For workspaces with the earlier revision of 0004 already applied, run
  these commands from the firmware root with the pinned Zephyr checkout.
  Stop on a conflict and keep other local changes.

  ```bash
  set -euo pipefail
  path=patches/zephyr/0004-phy-mii-recover-negotiation.patch
  git show "bb007a1:$path" | git -C ../zephyr apply --reverse --check
  git show "bb007a1:$path" | git -C ../zephyr apply --reverse
  git -C ../zephyr apply "$PWD/$path"
  git -C ../zephyr apply --reverse --check "$PWD/$path"
  ```

- `0001-ethernet-esp32s31-from-pr127887.patch`: ESP32-S31 EMAC support from
  upstream PR #127887 (driver, RMII/RGMII, DTS node, pinctrl macros, Kconfig).
  Ten commits of the PR, the coreboard board/sample commits left out. Drop it
  once the pinned Zephyr revision contains the PR.
- `0002-soc-esp32s31-invalidate-l1-cache-after-mmu-remap.patch`: the simple-boot
  loader invalidates the L1 cache for the IROM/DROM ranges after remapping the
  flash MMU, as upstream already does for ESP32-P4. Fixes the dmis31-test
  image hanging on every power-on at its first flash-resident call. Verified
  on the board: the image now boots from RESET to the shell. Worth sending
  upstream.
- `0003-soc-esp32s31-net-buffers-in-spiram.patch`: adds
  `SOC_FAMILY_ESPRESSIF_SPIRAM_NET_ALLOC`, which links only net_pkt.c's
  .noinit data (net_pkt slabs, net_buf pools and their data) into PSRAM,
  without the Wi-Fi driver, so an Ethernet-only build can use it. Unlike
  `ESP32_WIFI_NET_ALLOC_SPIRAM`, network thread stacks and the TCP connection
  slab stay in SRAM, which stays usable while the cache is off for a flash
  write. eth_esp32 copies frames out of its own DMA buffers (DRAM_ATTR),
  which stay in SRAM. With 128 x 1536-byte buffers in PSRAM, TCP throughput
  rises from about 12 to about 16-21 Mbit/s and SRAM use drops from 92 % to 71 %.
