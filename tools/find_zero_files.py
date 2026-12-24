#!/usr/bin/env python3
"""
find_zero_files.py - list the files that hold nothing but zero bytes.

A damaged Platform Builder disc or copy can contain such files (one of the
VR4100 library discs used for this project had 1314 of them); the build then
fails with odd linker errors. Run it on the mounted disc images or on
C:\\WINCE300 before building.

Usage:
    python3 tools/find_zero_files.py PATH [PATH...]
"""
import sys
from pathlib import Path

CHUNK = 1 << 20


def is_all_zero(path):
    with open(path, "rb") as stream:
        while True:
            block = stream.read(CHUNK)
            if not block:
                return True
            if block.count(0) != len(block):
                return False


def main():
    if len(sys.argv) < 2:
        print(__doc__.strip())
        return 2
    found = 0
    checked = 0
    for root in map(Path, sys.argv[1:]):
        files = [root] if root.is_file() else (p for p in root.rglob("*") if p.is_file())
        for path in files:
            try:
                if path.stat().st_size == 0:
                    continue
                checked += 1
                if is_all_zero(path):
                    print(path)
                    found += 1
            except OSError as error:
                print(f"{path}: {error}", file=sys.stderr)
    print(f"{checked} files checked, {found} filled with zeros", file=sys.stderr)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
