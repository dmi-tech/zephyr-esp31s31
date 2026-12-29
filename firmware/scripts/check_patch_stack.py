#!/usr/bin/env python3
"""Verify a cumulative patch stack, or resume a known prefix during bootstrap."""
import argparse
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory


def check(repo, patches, apply=False):
    # The pinned stacks modify existing tracked files. Reconstruct only these
    # paths from HEAD, without touching the dependency's branches or index.
    files = set()
    for patch in patches:
        for name in re.findall(r"^(?:--- a/|\+\+\+ b/)([^\t\n]+)", patch.read_text(), re.M):
            path = Path(name)
            if path.is_absolute() or ".." in path.parts:
                raise ValueError("unexpected patch path")
            files.add(path)
    if not files:
        raise ValueError("no patch paths")
    current = {path: (repo / path).read_bytes() for path in sorted(files)}
    with TemporaryDirectory() as temp:
        # TMPDIR may be inside an unrelated repository.
        subprocess.run(["git", "init", "-q"], cwd=temp, check=True)
        for path in current:
            target = Path(temp) / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(subprocess.check_output(["git", "-C", repo, "show", f"HEAD:{path}"]))

        def mismatch():
            return next((p for p, data in current.items() if (Path(temp) / p).read_bytes() != data), None)

        start = 0 if apply and not mismatch() else None
        for pos, patch in enumerate(patches, 1):
            subprocess.run(["git", "apply", patch.resolve()], cwd=temp, check=True)
            if apply and not mismatch():
                start = pos
        changed = mismatch()
        if changed is None:
            return
        if start is None:
            raise SystemExit(f"Mismatch in patched source: {changed}")
        # The entire series has already been exercised on the temporary copy.
        # Never reverse-apply an older patch over a newer one.
        for patch in patches[start:]:
            subprocess.run(["git", "apply", patch.resolve()], cwd=repo, check=True)
            print(f"[OK] applied: {patch.name}")
        for path in current:
            if (repo / path).read_bytes() != (Path(temp) / path).read_bytes():
                raise SystemExit(f"Mismatch after applying patches: {path}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--apply", action="store_true", help="apply only the missing suffix")
    cli.add_argument("repo", type=Path)
    cli.add_argument("patches", type=Path, nargs="+")
    args = cli.parse_args()
    check(args.repo, args.patches, args.apply)
