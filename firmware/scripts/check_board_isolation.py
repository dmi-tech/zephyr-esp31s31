#!/usr/bin/env python3
"""Check owned production sources and optional resolved compiler inputs."""
import argparse
from functools import lru_cache
import json
from pathlib import Path
import re
import shlex

FOREIGN = re.compile(r"imx93|stm32|mcxn947|pse84", re.IGNORECASE)
SUFFIXES = {".c", ".h", ".cc", ".cpp", ".cxx", ".cmake", ".conf", ".overlay", ".dts", ".dtsi"}


@lru_cache(maxsize=None)
def resolved(path):
    return path.resolve()


def within(path, root):
    return resolved(path).is_relative_to(resolved(root))


def audit(root, databases=()):
    root = Path(root).resolve()
    findings = []
    count = 0
    for tree in ("apps", "boards", "cmake"):
        folder = root / tree
        for path in folder.rglob("*"):
            if any(part in {"tests", "node_modules", "build", "dist", ".git", "__pycache__"}
                   for part in path.relative_to(root).parts):
                continue
            if path.is_symlink():
                findings.append(f"{path}: symlinked owned input")
                continue
            if not path.is_file() or not (path.suffix in SUFFIXES or
                    path.name == "CMakeLists.txt" or path.name.startswith("Kconfig")):
                continue
            count += 1
            text = path.read_text(encoding="utf-8")
            for line_number, line in enumerate(text.splitlines(), 1):
                if FOREIGN.search(line):
                    findings.append(f"{path}:{line_number}: foreign-board token")
            if path.suffix == ".cmake" or path.name == "CMakeLists.txt":
                # Literal relative imports and standard current-directory variables.
                for token in re.findall(r'[^\s"();]+\.(?:c|h|cc|cpp|cmake)', text):
                    token = token.replace("${CMAKE_CURRENT_LIST_DIR}", str(path.parent))
                    token = token.replace("${CMAKE_CURRENT_SOURCE_DIR}", str(path.parent))
                    token = token.replace("${CMAKE_CURRENT_FUNCTION_LIST_DIR}", str(path.parent))
                    if "$" not in token:
                        candidate = Path(token) if Path(token).is_absolute() else path.parent / token
                        if not within(candidate, root):
                            findings.append(f"{path}: source import escapes owned root: {token}")
    if count == 0:
        findings.append("zero eligible production sources")
    # Board-owned and board-local pinned dependencies are allowed. No sibling
    # board repository or untracked shared-source directory is an input root.
    allowed = [root] + [root.parent / name for name in ("zephyr", "modules", "bootloader", "tools")]
    units = 0
    for database in databases:
        entries = json.loads(Path(database).read_text(encoding="utf-8"))
        if not entries:
            findings.append(f"{database}: empty compile database")
        for entry in entries:
            units += 1
            cwd = Path(entry["directory"])
            args = entry.get("arguments") or shlex.split(entry["command"])
            inputs = [entry["file"]]
            for index, arg in enumerate(args):
                if arg in {"-I", "-isystem", "-iquote", "-include", "-imacros"} and index + 1 < len(args):
                    inputs.append(args[index + 1])
                elif arg.startswith("-I"):
                    inputs.append(arg[2:])
            for value in inputs:
                path = Path(value) if Path(value).is_absolute() else cwd / value
                if not any(within(path, base) for base in allowed):
                    findings.append(f"{database}: external compiler input: {path}")
    return {"sources_scanned": count, "translation_units": units, "findings": findings}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--compile-commands", type=Path, action="append", default=[])
    args = parser.parse_args()
    result = audit(args.root, args.compile_commands)
    print(json.dumps(result, indent=2))
    return bool(result["findings"])


if __name__ == "__main__":
    raise SystemExit(main())
