"""Fetch the pinned fixed-point codec and optional DMIS31 radio binaries."""
import argparse
import hashlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import tarfile
from tempfile import TemporaryDirectory
from urllib.request import urlopen

import yaml

ROOT = Path(__file__).resolve().parents[2]
HAL = ROOT / "modules/hal/espressif"
OPUS = "opus-1.5.2"
SHA = "65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1"


def fetch(source, sha, dest):
    if dest.is_file() and hashlib.sha256(dest.read_bytes()).hexdigest() == sha:
        return
    with urlopen(source, timeout=45) as r:
        data = r.read(16 << 20)
    if hashlib.sha256(data).hexdigest() != sha:
        raise ValueError(f"Unexpected digest for {dest.name}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(data)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--wifi", action="store_true")
    args = parser.parse_args()
    lib = ROOT / "modules/lib"
    lib.mkdir(exist_ok=True)
    if not (lib / "opus").exists():
        with TemporaryDirectory(dir=lib) as temp:
            name = OPUS + ".tar.gz"
            path = Path(temp) / name
            fetch("https://downloads.xiph.org/releases/opus/" + name, SHA, path)
            with tarfile.open(path) as pack:
                pack.extractall(temp, filter="data")
            (Path(temp) / OPUS).rename(lib / "opus")
    if args.wifi:
        manifest = yaml.safe_load((HAL / "zephyr/module.yml").read_text())
        # Zephyr verifies the entire HAL manifest, including non-linked variants.
        def install(blob):
            if not blob["url"].startswith("https://github.com/espressif/") or ".." in blob["path"]:
                raise ValueError("Unexpected HAL source")
            print(blob["path"], flush=True)
            url = blob["url"].replace("github.com/", "raw.githubusercontent.com/").replace("/raw/", "/")
            fetch(url, blob["sha256"], HAL / "zephyr/blobs" / blob["path"])

        with ThreadPoolExecutor(max_workers=5) as pool:
            list(pool.map(install, manifest["blobs"]))


if __name__ == "__main__":
    main()
