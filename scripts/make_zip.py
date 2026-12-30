#!/usr/bin/env python3
"""Create a deterministic zip archive from a directory.

Usage: python scripts/make_zip.py --root dist/payload --out dist/pkg.zip
"""

from __future__ import annotations

import argparse
import os
import zipfile
from pathlib import Path

FIXED_TIME = (2026, 1, 1, 0, 0, 0)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--include", action="append", default=[],
                        help="Optional relative file prefix to include (repeatable).")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    out = Path(args.out).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    includes = [p.replace("\\", "/").rstrip("/") for p in args.include]

    files = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for name in sorted(filenames):
            path = Path(dirpath) / name
            rel = path.relative_to(root).as_posix()
            if includes and not any(rel == p or rel.startswith(p + "/") for p in includes):
                continue
            files.append((rel, path))
    files.sort()
    if not files:
        raise SystemExit("refusing to create an empty archive")

    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for rel, path in files:
            info = zipfile.ZipInfo(rel, date_time=FIXED_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            archive.writestr(info, path.read_bytes())
    print(f"Created {out} ({len(files)} files, {out.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
