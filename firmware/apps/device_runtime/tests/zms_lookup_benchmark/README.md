# ZMS encrypted-store lookup regression benchmark

This host-only application links the workspace's pinned Zephyr settings/ZMS and
flash simulator, without mocks of their algorithms. Synthetic opaque values
stand in for encrypted credentials (16 x 512 bytes) and durable OTA state
(6144 bytes). The read callback deliberately returns zero, matching
`subsys/secure_storage/src/its/store/settings.c`. No real credentials, device
access, firmware writes, or host networking are involved.

From the firmware repository root:

```sh
../.venv/bin/west build -b native_sim/native/64 \
  -d build/native_sim/zms-lookup-baseline \
  apps/device_runtime/tests/zms_lookup_benchmark
../.venv/bin/west build -b native_sim/native/64 \
  -d build/native_sim/zms-lookup-cache \
  apps/device_runtime/tests/zms_lookup_benchmark -- \
  -DCONFIG_ZMS_LOOKUP_CACHE=y -DCONFIG_ZMS_LOOKUP_CACHE_SIZE=128
python3 apps/device_runtime/tests/zms_lookup_benchmark/run_benchmark.py \
  build/native_sim/zms-lookup-baseline/zephyr/zephyr.exe \
  build/native_sim/zms-lookup-cache/zephyr/zephyr.exe
```

Every fixture is created by the cache-off binary, with 0, 32, or 128 appended
state updates. Separate process invocations cold-mount byte-identical copies
and perform 72 point lookups, including missing keys. The assertion requires
more than 50% fewer flash reads **including cache rebuild/mount cost**. It also
checks printed cache variant flags and that mount/reads do not change any media
byte. Cached overwrite, delete, reinsertion, and 128 further state updates must
survive fresh cache-off and cache-on mounts. A flash-erase counter assertion
proves the churn actually exercises backend garbage collection.

TDD red: pass the baseline executable as both arguments. The read-count
assertion fails (143091 vs 143091), before the variant-label guard.

Measured with pinned Zephyr `60dde3fd9b62`:

| Prior updates | Baseline mount + queries | Lookup128 mount + queries | Reduction |
| --- | ---: | ---: | ---: |
| 0 | 671 + 142420 | 187 + 21292 | 85.0% |
| 32 | 966 + 178912 | 320 + 18732 | 89.4% |
| 128 | 857 + 148828 | 398 + 19672 | 86.6% |

The small 128 KiB partition deliberately forces garbage collection, so counts
need not grow monotonically with history. These deterministic read counts
measure storage work, not hardware QSPI timings, TLS latency, or OTA completion.
The production change enables only the upstream 128-entry metadata lookup
cache (1024 bytes per ZMS instance). Linked-list caching and subtree fast-path
loading remain disabled; persistent IDs, data format, cryptography, and boot
deadlines are unchanged.
