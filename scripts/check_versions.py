#!/usr/bin/env python3
"""Fail if the application version is not consistent across the repository."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def find(pattern: str, text: str, rel: str) -> str:
    match = re.search(pattern, text, re.MULTILINE)
    if not match:
        raise SystemExit(f"Could not find version pattern in {rel}: {pattern}")
    return match.group(1)


def main() -> int:
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?", version):
        raise SystemExit(f"VERSION is not a semantic version: {version!r}")

    found = {
        "engine/Cargo.toml": find(r'^version\s*=\s*"([^"]+)"', read("engine/Cargo.toml"), "engine/Cargo.toml"),
        "obs-plugin/CMakeLists.txt": find(r"^\s*VERSION\s+([0-9.]+)", read("obs-plugin/CMakeLists.txt"), "obs-plugin/CMakeLists.txt"),
        "obs-plugin/src/version.h": find(r'#define\s+TLD_PLUGIN_VERSION\s+"([^"]+)"', read("obs-plugin/src/version.h"), "obs-plugin/src/version.h"),
        "engine/connector-bridge/package.json": json.loads(read("engine/connector-bridge/package.json"))["version"],
    }
    lock = json.loads(read("engine/connector-bridge/package-lock.json"))
    found["engine/connector-bridge/package-lock.json"] = lock["version"]
    found["engine/connector-bridge/package-lock.json (root package)"] = lock["packages"][""]["version"]

    # Workspace member versions must inherit from workspace.package.version and
    # must not hard-code a different version.
    for cargo in sorted((ROOT / "engine" / "crates").glob("*/Cargo.toml")):
        text = cargo.read_text(encoding="utf-8")
        member = re.search(r'^version\s*=\s*"([^"]+)"', text, re.MULTILINE)
        rel = str(cargo.relative_to(ROOT)).replace("\\", "/")
        if member:
            found[rel] = member.group(1)
        elif re.search(r'^version\.workspace\s*=\s*true', text, re.MULTILINE):
            found[rel + " (workspace)"] = version
        else:
            raise SystemExit(f"No version or version.workspace in {rel}")

    mismatches = {k: v for k, v in found.items() if v != version}
    if mismatches:
        print(f"Version mismatch: VERSION is {version}", file=sys.stderr)
        for name, value in sorted(mismatches.items()):
            print(f"  {name}: {value}", file=sys.stderr)
        return 1
    print(f"Version check OK: {version} ({len(found)} locations)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
