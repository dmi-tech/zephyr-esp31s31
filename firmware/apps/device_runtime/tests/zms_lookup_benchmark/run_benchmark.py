#!/usr/bin/env python3
"""Compare pinned backend binaries on identical cache-off-created media."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def run(binary, media, *options):
    result = subprocess.run(
        [str(binary), f"-flash={media}", *options],
        check=True, capture_output=True, text=True, timeout=120,
    )
    if "PROJECT EXECUTION SUCCESSFUL" not in result.stdout:
        raise AssertionError(result.stdout + result.stderr)
    match = re.search(r"BENCH mount_reads=(\d+) query_reads=(\d+) total_reads=(\d+) "
                      r"lookup=(\d+) ll=(\d+)",
                      result.stdout)
    return tuple(map(int, match.groups())) if match else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    baseline, candidate = args.baseline.resolve(), args.candidate.resolve()
    with tempfile.TemporaryDirectory(prefix="otafleet-zms-benchmark-") as temp:
        root = Path(temp)
        for updates in (0, 32, 128):
            original = root / f"seed-{updates}.bin"
            run(baseline, original, f"-seed_updates={updates}")
            digest = hashlib.sha256(original.read_bytes()).digest()
            totals = []
            flags = []
            for label, binary in (("baseline", baseline), ("candidate", candidate)):
                media = root / f"{label}-{updates}.bin"
                shutil.copyfile(original, media)
                measurements = run(binary, media)
                assert hashlib.sha256(media.read_bytes()).digest() == digest, (
                    "Cold mount and reads must not rewrite valid existing media"
                )
                totals.append(measurements[2])
                flags.append(measurements[3:])
                print(f"updates={updates} {label}: mount={measurements[0]} "
                      f"query={measurements[1]} total={measurements[2]}", flush=True)
            # Deterministic backend calls, not host wall time. Include mount rebuild cost.
            assert totals[1] * 2 < totals[0], (
                f"Expected >50% reduction including cold mount: {totals}"
            )
            assert flags == [(0, 0), (1, 0)], f"Wrong benchmark cache variants: {flags}"
            # Cached writes/GC must remain readable after a fresh uncached mount.
            run(candidate, media, "-churn_updates=128")
            run(baseline, media)
            run(candidate, media)
    print("PASS: cold mount savings, byte-identical read-only media, "
          "overwrite/delete/reinsert, GC and cache-off/cache-on remount compatibility")


if __name__ == "__main__":
    main()
