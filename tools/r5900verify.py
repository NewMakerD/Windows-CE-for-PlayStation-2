#!/usr/bin/env python3
"""
r5900verify.py - check that NK.BIN really holds the modules r5900fix.py
patched, not the originals.

makeimg builds the image from the flat release directory. If a patched
module did not get there (a read-only file, a copy that failed), the image
still boots in an emulator, which has no R5900 short-loop erratum and no
COP0 hazards, but not reliably on a console. This compares the code of each
module in the image with both versions of it at the words the patch changed
(leaving out J/JAL and relocated words, which romimage rewrites).

Usage:
    python3 tools/r5900verify.py out/ce/NK.BIN out/ce/modules_fixed --original out/ce/modules

Exit status 1 if a module in the image is still the original.
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import r5900scan  # noqa: E402

IMAGE_SCN_CNT_CODE = 0x00000020
ROM_SCN_COMPRESSED = 0x00002000
TOC_ENTRY_SIZE = 32
ROMHDR_SIZE = 0x54
O32_ROM_SIZE = 24


class RomImage:
    """The modules of a Windows CE BIN image (records "B000FF")."""

    def __init__(self, path):
        raw = Path(path).read_bytes()
        if raw[:7] != b"B000FF\n":
            raise ValueError(f"{path}: not a Windows CE BIN file")
        self.base, size = struct.unpack_from("<II", raw, 7)
        self.memory = bytearray(size)
        pos = 15
        while pos + 12 <= len(raw):
            dest, length, checksum = struct.unpack_from("<III", raw, pos)
            pos += 12
            if dest == 0 and checksum == 0:
                break
            self.memory[dest - self.base:dest - self.base + length] = raw[pos:pos + length]
            pos += length

    def u32(self, address):
        return struct.unpack_from("<I", self.memory, address - self.base)[0]

    def u16(self, address):
        return struct.unpack_from("<H", self.memory, address - self.base)[0]

    def string(self, address):
        start = address - self.base
        return self.memory[start:self.memory.index(0, start)].decode("ascii", "replace")

    def modules(self):
        """{lower-case name: [(rva, size, rom address, flags) of each section]}"""
        toc = self.u32(self.base + 0x44)
        result = {}
        for index in range(self.u32(toc + 16)):
            entry = toc + ROMHDR_SIZE + TOC_ENTRY_SIZE * index
            name = self.string(self.u32(entry + 16))
            e32, o32 = self.u32(entry + 20), self.u32(entry + 24)
            sections = []
            for k in range(self.u16(e32)):
                vsize, rva, psize, dataptr, _, flags = struct.unpack_from(
                    "<6I", self.memory, o32 + O32_ROM_SIZE * k - self.base)
                sections.append((rva, min(vsize, psize), dataptr, flags))
            result[name.lower()] = sections
        return result


def text_words(module):
    rva, _, raw_offset, raw_size = module.sections[".text"]
    count = raw_size // 4
    return rva, list(struct.unpack_from(f"<{count}I", module.data, raw_offset))


def relocated(module):
    return {rva for _, rva, _ in module.relocations()}


def is_jump(word):
    return word >> 26 in (2, 3)


def check(rom_sections, original, patched):
    """(sites, patched, original, other) for one module, or None."""
    text_rva, before = text_words(original)
    patched_rva, after = text_words(patched)
    if patched_rva != text_rva:
        return None
    skip = relocated(original) | relocated(patched)
    code = [s for s in rom_sections if s[0] == text_rva and s[3] & IMAGE_SCN_CNT_CODE]
    if not code or code[0][3] & ROM_SCN_COMPRESSED:
        return None
    _, size, dataptr, _ = code[0]
    counts = [0, 0, 0, 0]
    for index in range(min(len(before), len(after), size // 4)):
        old, new = before[index], after[index]
        rva = text_rva + 4 * index
        if old == new or is_jump(old) or is_jump(new) or rva in skip or rva - 4 in skip:
            continue
        word = struct.unpack_from("<I", rom.memory, dataptr + 4 * index - rom.base)[0]
        counts[0] += 1
        counts[1 if word == new else 2 if word == old else 3] += 1
    return counts if counts[0] else None


def main():
    global rom
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("image", help="NK.BIN")
    parser.add_argument("patched", help="folder with the modules r5900fix.py wrote")
    parser.add_argument("--original", required=True, help="folder with the modules before the patch")
    arguments = parser.parse_args()

    rom = RomImage(arguments.image)
    in_image = rom.modules()
    failed = 0
    print(f"{'module':16s} {'sites':>6s} {'patched':>8s} {'original':>9s} {'other':>6s}  verdict")
    for patched_path in sorted(Path(arguments.patched).iterdir()):
        if patched_path.suffix.lower() not in (".exe", ".dll", ".cpl", ".acm"):
            continue
        original_path = Path(arguments.original) / patched_path.name
        sections = in_image.get(patched_path.name.lower())
        if sections is None or not original_path.exists():
            continue
        counts = check(sections, r5900scan.PeModule(original_path), r5900scan.PeModule(patched_path))
        if counts is None:
            continue
        sites, good, old, other = counts
        if good * 100 >= sites * 95:
            verdict = "patched"
        elif old * 100 >= sites * 95:
            verdict = "ORIGINAL - the patch did not reach the image"
            failed += 1
        else:
            verdict = "different build"
        print(f"{patched_path.name:16s} {sites:6d} {good:8d} {old:9d} {other:6d}  {verdict}")
    if failed:
        print(f"\n{failed} module(s) in {arguments.image} are not patched for the R5900")
    return 1 if failed else 0


rom = None

if __name__ == "__main__":
    sys.exit(main())
