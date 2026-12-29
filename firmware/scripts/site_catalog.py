#!/usr/bin/env python3
"""Resolve OTA endpoints from reviewed, board-agnostic site data."""

import argparse
import json
from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_CATALOG = ROOT / "config/site-catalog.json"
SITE_NAME = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,30}[a-z0-9])?")
HOST_LABEL = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?")


def validate_host(value, *, allow_empty=False):
    if allow_empty and value == "":
        return value
    if not isinstance(value, str) or len(value) > 127:
        raise ValueError("artifact_host must be a DNS hostname")
    labels = value.split(".")
    if len(labels) < 2 or any(not HOST_LABEL.fullmatch(label) for label in labels):
        raise ValueError("artifact_host must be a DNS hostname")
    return value


def load_catalog(path):
    document = json.loads(path.read_text())
    if not isinstance(document, dict) or set(document) != {
        "schema_version", "default_site", "console_host", "sites"
    }:
        raise ValueError("invalid site catalog fields")
    if document["schema_version"] != 3:
        raise ValueError("unsupported site catalog schema_version")
    sites = document["sites"]
    console_host = validate_host(document["console_host"])
    if not isinstance(sites, dict) or not sites:
        raise ValueError("sites must be a nonempty object")
    for name, site in sites.items():
        if not SITE_NAME.fullmatch(name):
            raise ValueError(f"invalid site name: {name}")
        if not isinstance(site, dict) or set(site) != {
            "artifact_host", "control_host", "control_relay_host", "time_host"
        }:
            raise ValueError(f"invalid fields for site: {name}")
        validate_host(site["artifact_host"])
        validate_host(site["control_host"])
        validate_host(site["control_relay_host"], allow_empty=True)
        validate_host(site["time_host"])
        if console_host in {
            site["artifact_host"], site["control_host"],
            site["control_relay_host"], site["time_host"],
        }:
            raise ValueError("console_host cannot be used as a device endpoint")
    default = document["default_site"]
    if default not in sites:
        raise ValueError("default_site is not present in sites")
    return document


def resolve(document, site=None, field="artifact_host"):
    if field not in {
        "artifact_host", "control_host", "control_relay_host", "time_host"
    }:
        raise ValueError(f"unsupported site field: {field}")
    selected = site or document["default_site"]
    try:
        return document["sites"][selected][field]
    except KeyError as error:
        raise ValueError(f"unknown site: {selected}") from error


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, default=DEFAULT_CATALOG)
    parser.add_argument("--site")
    parser.add_argument(
        "--field",
        choices=("artifact_host", "control_host", "control_relay_host", "time_host"),
        default="artifact_host",
    )
    args = parser.parse_args(argv)
    try:
        print(resolve(load_catalog(args.catalog), args.site, args.field))
        return 0
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"[ERR] {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
