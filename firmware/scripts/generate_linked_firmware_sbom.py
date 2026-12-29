#!/usr/bin/env python3
"""Create an SPDX 2.3 SBOM from the components linked into a Zephyr image.

Zephyr's ``modules-deps.spdx`` intentionally inventories every module present in
the west workspace.  It is useful provenance, but it is not a deployable-image
SBOM.  This tool uses ``build.spdx`` to select only module targets linked into
the image, then carries their revision, package URL, and source-license metadata
into an artifact-centric SPDX document.
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import re
import sys
from typing import Any


FIELD_MAP = {
    "PackageName": "name",
    "SPDXID": "SPDXID",
    "PackageVersion": "versionInfo",
    "PackageDownloadLocation": "downloadLocation",
    "PackageLicenseConcluded": "licenseConcluded",
    "PackageLicenseDeclared": "licenseDeclared",
    "PackageCopyrightText": "copyrightText",
    "PackageSupplier": "supplier",
}


def parse_packages(path: Path) -> dict[str, dict[str, Any]]:
    packages: dict[str, dict[str, Any]] = {}
    current: dict[str, Any] | None = None
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        if raw_line.startswith("PackageName: "):
            current = {"name": raw_line.split(": ", 1)[1]}
            continue
        if current is None:
            continue
        if not raw_line:
            spdx_id = current.get("SPDXID")
            if spdx_id:
                packages[spdx_id] = current
            current = None
            continue
        key, separator, value = raw_line.partition(": ")
        if not separator:
            continue
        if key in FIELD_MAP:
            current[FIELD_MAP[key]] = value
        elif key == "ExternalRef":
            category, reference_type, locator = value.split(" ", 2)
            current.setdefault("externalRefs", []).append(
                {
                    "referenceCategory": category,
                    "referenceType": reference_type,
                    "referenceLocator": locator,
                }
            )
    if current and current.get("SPDXID"):
        packages[current["SPDXID"]] = current
    return packages


def parse_west_projects(path: Path) -> dict[str, dict[str, Any]]:
    projects: dict[str, dict[str, Any]] = {}
    for line_number, raw_line in enumerate(
        path.read_text(encoding="utf-8").splitlines(), start=1
    ):
        fields = raw_line.split("\t")
        if len(fields) != 3:
            raise ValueError(
                f"west project provenance is invalid at line {line_number}"
            )
        name, revision, url = fields
        if (
            not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", name)
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]{0,255}", revision)
            or not url
            or any(character in url for character in "\r\n\t")
        ):
            raise ValueError(
                f"west project provenance is invalid at line {line_number}"
            )
        projects[name] = {
            "name": name,
            "versionInfo": revision,
            "downloadLocation": (
                "NOASSERTION" if url == "N/A" else f"{url}@{revision}"
            ),
        }
    return projects


def linked_module_names(build_spdx: Path) -> list[str]:
    modules: set[str] = set()
    for line in build_spdx.read_text(encoding="utf-8").splitlines():
        if not line.startswith("PackageName: modules"):
            continue
        name = line.split(": ", 1)[1]
        if name.startswith("modules__"):
            modules.add(name.removeprefix("modules__"))
        elif name.startswith("modules_"):
            modules.add(name.removeprefix("modules_"))
    return sorted(modules)


def package_id(module_name: str, suffix: str) -> str:
    return f"SPDXRef-{module_name.replace('_', '-')}-{suffix}"


def component_package(
    module_name: str,
    dependency: dict[str, Any] | None,
    source: dict[str, Any] | None,
    west_project: dict[str, Any] | None,
) -> dict[str, Any]:
    if dependency is None and source is None and west_project is None:
        raise ValueError(f"SPDX metadata is missing for linked module {module_name!r}")
    dependency = dependency or west_project or {}
    source = source or {}
    package: dict[str, Any] = {
        "name": dependency.get("name", source.get("name", module_name))
        .removesuffix("-deps")
        .removesuffix("-sources"),
        "SPDXID": f"SPDXRef-Component-{module_name.replace('_', '-')}",
        "downloadLocation": source.get(
            "downloadLocation", dependency.get("downloadLocation", "NOASSERTION")
        ),
        "filesAnalyzed": False,
        "licenseConcluded": source.get("licenseConcluded", "NOASSERTION"),
        "licenseDeclared": source.get("licenseDeclared", "NOASSERTION"),
        "copyrightText": source.get("copyrightText", "NOASSERTION"),
        "comment": "Linked component selected from the Zephyr build target graph.",
    }
    version = dependency.get("versionInfo", source.get("versionInfo"))
    if version:
        package["versionInfo"] = version
    if dependency.get("supplier"):
        package["supplier"] = dependency["supplier"]
    if dependency.get("externalRefs"):
        package["externalRefs"] = dependency["externalRefs"]
    return package


def created_timestamp() -> str:
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    moment = (
        dt.datetime.fromtimestamp(int(epoch), tz=dt.timezone.utc)
        if epoch is not None
        else dt.datetime.now(tz=dt.timezone.utc)
    )
    return moment.replace(microsecond=0).isoformat().replace("+00:00", "Z")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def make_document(args: argparse.Namespace) -> dict[str, Any]:
    dependencies = parse_packages(args.modules_spdx)
    sources = parse_packages(args.sources_spdx)
    west_projects_path = getattr(args, "west_projects", None)
    west_projects = (
        parse_west_projects(west_projects_path) if west_projects_path else {}
    )
    module_names = ["zephyr", *linked_module_names(args.build_spdx)]
    components = [
        component_package(
            name,
            dependencies.get(package_id(name, "deps")),
            sources.get(package_id(name, "sources")),
            west_projects.get(name),
        )
        for name in module_names
    ]
    artifact_digest = sha256(args.artifact)
    artifact_id = "SPDXRef-Firmware"
    app_id = "SPDXRef-Component-application"
    app_package = {
        "name": args.name,
        "SPDXID": app_id,
        "versionInfo": args.source_revision,
        "downloadLocation": args.source_uri,
        "filesAnalyzed": False,
        "licenseConcluded": "NOASSERTION",
        "licenseDeclared": "NOASSERTION",
        "copyrightText": "NOASSERTION",
        "comment": "Application sources linked into the firmware artifact.",
    }
    firmware_package = {
        "name": args.name,
        "SPDXID": artifact_id,
        "versionInfo": args.version,
        "downloadLocation": "NOASSERTION",
        "filesAnalyzed": False,
        "primaryPackagePurpose": "FIRMWARE",
        "licenseConcluded": "NOASSERTION",
        "licenseDeclared": "NOASSERTION",
        "copyrightText": "NOASSERTION",
        "checksums": [{"algorithm": "SHA256", "checksumValue": artifact_digest}],
        "comment": (
            f"Immutable artifact {args.artifact.name}; linked components are derived "
            "from build.spdx. The complete workspace inventory remains available in "
            "modules-deps.spdx."
        ),
    }
    relationships = [
        {
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": artifact_id,
        },
        {
            "spdxElementId": artifact_id,
            "relationshipType": "CONTAINS",
            "relatedSpdxElement": app_id,
        },
    ]
    relationships.extend(
        {
            "spdxElementId": artifact_id,
            "relationshipType": "CONTAINS",
            "relatedSpdxElement": component["SPDXID"],
        }
        for component in components
    )
    return {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"{args.name}-{args.version}-linked-firmware",
        "documentNamespace": (
            f"https://spdx.dmi.local/otafleet/{args.name}/{args.version}/{artifact_digest}"
        ),
        "creationInfo": {
            "created": created_timestamp(),
            "creators": ["Tool: dmi-generate-linked-firmware-sbom"],
        },
        "documentComment": (
            "Artifact-centric SBOM. Component membership comes from Zephyr's actual "
            "build targets, not from every module checked out by west."
        ),
        "packages": [firmware_package, app_package, *components],
        "relationships": relationships,
    }


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact", type=Path, required=True)
    parser.add_argument("--build-spdx", type=Path, required=True)
    parser.add_argument("--modules-spdx", type=Path, required=True)
    parser.add_argument("--sources-spdx", type=Path, required=True)
    parser.add_argument("--west-projects", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--name", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--source-uri", required=True)
    parser.add_argument("--source-revision", required=True)
    args = parser.parse_args()
    for path in (args.artifact, args.build_spdx, args.modules_spdx, args.sources_spdx):
        if not path.is_absolute() or not path.is_file() or path.is_symlink():
            parser.error(f"input must be an absolute regular file: {path}")
    if args.west_projects is not None and (
        not args.west_projects.is_absolute()
        or not args.west_projects.is_file()
        or args.west_projects.is_symlink()
    ):
        parser.error("--west-projects must be an absolute regular file")
    if not args.output.is_absolute() or args.output.is_symlink():
        parser.error("--output must be an absolute, non-symlink path")
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", args.version):
        parser.error("--version must be numeric major.minor.patch")
    return args


def main() -> int:
    args = parse_args()
    try:
        document = make_document(args)
    except ValueError as error:
        print(f"[ERR] {error}", file=sys.stderr)
        return 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    temporary = args.output.with_name(f".{args.output.name}.{os.getpid()}.tmp")
    temporary.write_text(
        json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    os.replace(temporary, args.output)
    print(
        f"[SBOM] {args.output}: {len(document['packages'])} linked packages",
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
