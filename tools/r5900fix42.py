#!/usr/bin/env python3
"""
r5900fix42.py - r5900fix.py for the Windows CE .NET 4.2 image (PS2DESK).

r5900fix.py rewrites the loops the R5900 short-loop erratum hits and puts
the SYNC.P the R5900 needs into the kernel's COP0 code. Its kernel tables
describe the 3.0 kernel as the 3.0 OAL patches it at boot. The 4.2 OAL
patches no kernel code (the EE changes are in its own copies of except.s
and startup.s), so here:

  * no word is frozen for an OAL patch and no code is dead;
  * code the 4.2 kernel copies to an exception vector (InstallHandler) runs
    at another address: TLBMissHandler (0x80 bytes, to 0x80000000) and the
    OAL's CacheErrorHandler (to 0x80000100). Its loops are left alone and
    its COP0 hazards are fixed in place only (a NOP becomes SYNC.P, or
    instructions shift into a neighbouring NOP) - never through a stub,
    which a copy could not reach;
  * the five words of INTERRUPTS_ON that oal42.c compares at boot
    (ConfigureEeInterruptEnable) must come out unchanged.

New base relocations (for the J instructions into the stubs) are merged
into the table, one block per page in ascending order: romimage of 4.2
ignores blocks appended after the table, as r5900fix.py writes them for 3.0.

The kernel module is kern.exe with kern.map next to it (r5900scan finds the
map by name). After writing, each copied handler is compared with the
original: only NOP -> SYNC.P and moves inside the handler are accepted.

Usage:
    python r5900fix42.py MODULE_OR_DIR... --out DIR [--rel RELDIR] [--report FILE]

--rel names the folder with the linker's .rel files (the flat release
directory); the updated ones are written next to the patched modules.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import r5900cop0  # noqa: E402
import r5900fix  # noqa: E402
import r5900scan  # noqa: E402

COPIED = [("TLBMissHandler", "TLBMissHandler_End"),
          ("CacheErrorHandler", "CacheErrorHandler_End")]
COMPARED_AT_BOOT = [("INTERRUPTS_ON", 5)]
SYNC_P = 0x0000040F
NOP = 0x00000000

r5900fix.OAL_PATCHED_WORDS = []
r5900fix.DEAD_CODE = []
r5900fix.PROTECTED = []


def relocation_units(table):
    """{page: [units]} of a base relocation table; a unit is (entry,) or, for
    HIGHADJ, (entry, low half). ABSOLUTE padding entries are dropped."""
    pages = {}
    offset = 0
    while offset + 8 <= len(table):
        page, size = struct.unpack_from("<II", table, offset)
        if size < 8:
            break
        count = (size - 8) // 2
        entries = struct.unpack_from("<%dH" % count, table, offset + 8)
        units = pages.setdefault(page, [])
        index = 0
        while index < count:
            entry = entries[index]
            kind = entry >> 12
            if kind == 4 and index + 1 < count:
                units.append((entry, entries[index + 1]))
                index += 2
                continue
            if kind:
                units.append((entry,))
            index += 1
        offset += size
    return pages


def extend_relocations(self, entries):
    """As r5900fix.PeImage.extend_relocations, but the new entries are merged
    into one block per page, pages ascending and offsets sorted, as a linker
    writes the table. romimage of 4.2 ignores blocks appended after the table
    (it applied none of them to the J instructions into the stubs)."""
    if not entries or self.relocations_stripped:
        return
    pages = relocation_units(self.relocation_table())
    for kind, rva in entries:
        pages.setdefault(rva & ~0xFFF, []).append(((kind << 12) | (rva & 0xFFF),))
    blocks = bytearray()
    for page in sorted(pages):
        units = sorted(pages[page], key=lambda unit: unit[0] & 0xFFF)
        items = [value for unit in units for value in unit]
        if len(items) % 2:
            items.append(0)
        blocks += struct.pack("<II", page, 8 + 2 * len(items))
        blocks += struct.pack("<%dH" % len(items), *items)
    table = bytes(blocks)

    reloc = self.section(".reloc")
    last = max(self.sections(), key=lambda entry: entry[2])
    if reloc is not None and reloc[0] == last[0] and reloc[2] == last[2] \
            and self.directory(r5900fix.BASERELOC_DIRECTORY)[0] == reloc[2]:
        self.grow_section(".reloc", len(table))
        self.data[reloc[4]:reloc[4] + len(table)] = table
        self.set_directory(r5900fix.BASERELOC_DIRECTORY, reloc[2], len(table))
        return
    if reloc is not None:
        self.data[reloc[1]:reloc[1] + 8] = b".oldrel\0"
    rva = self.add_section(".reloc", table, 0x42000040)
    self.set_directory(r5900fix.BASERELOC_DIRECTORY, rva, len(table))


r5900fix.PeImage.extend_relocations = extend_relocations


def copied_ranges(symbols):
    return [(symbols[start], symbols[end]) for start, end in COPIED
            if start in symbols and end in symbols]


def protected_ranges(self):
    return copied_ranges(self.symbols())


_plan_cop0 = r5900fix.Patch.plan_cop0


def plan_cop0(self, spans, plans):
    symbols = self.symbols()
    if "PS2TlbWriteIndexed" in symbols:
        raise SystemExit("PS2TlbWriteIndexed in the map: this is not the 4.2 kernel")
    r5900cop0.Planner.no_stub_ranges = copied_ranges(symbols)
    try:
        return _plan_cop0(self, spans, plans)
    finally:
        r5900cop0.Planner.no_stub_ranges = []


def in_place_only(method):
    def guarded(self, site):
        for low, high in getattr(self, "no_stub_ranges", ()):
            if low <= site.address < high:
                return False
        return method(self, site)
    guarded.__name__ = method.__name__
    return guarded


r5900fix.Patch.protected_ranges = protected_ranges
r5900fix.Patch.plan_cop0 = plan_cop0
r5900cop0.Planner.no_stub_ranges = []
r5900cop0.Planner.try_slot = in_place_only(r5900cop0.Planner.try_slot)
r5900cop0.Planner.try_stub = in_place_only(r5900cop0.Planner.try_stub)


def words_at(module_path, address, count):
    module = r5900scan.PeModule(module_path)
    data = Path(module_path).read_bytes()
    rva, _, raw, _ = module.sections[".text"]
    offset = address - module.image_base - rva + raw
    return list(struct.unpack_from("<%dI" % count, data, offset))


def check_kernel(original, patched):
    """Problems in the patched kernel's copied handlers and compared words."""
    patch = r5900fix.Patch(original)
    symbols = patch.symbols()
    problems = []
    for low, high in copied_ranges(symbols):
        count = (high - low) // 4
        before = words_at(original, low, count)
        after = words_at(patched, low, count)
        kept = [word for word in before if word != NOP]
        moved = [word for word in after if word not in (NOP, SYNC_P)]
        if kept != moved:
            problems.append("handler at %08X: instructions changed, not only moved" % low)
        for index, word in enumerate(after):
            kind = word >> 26
            if word in (NOP, SYNC_P):
                continue
            if kind in (0x04, 0x05, 0x06, 0x07, 0x14, 0x15, 0x16, 0x17) or \
                    (kind == 0x01 and (word >> 16) & 0x1F in (0, 1, 2, 3)):
                offset = (word & 0xFFFF) - ((word & 0x8000) << 1)
                target = low + 4 * index + 4 + 4 * offset
                if not low <= target < high:
                    problems.append("handler at %08X: branch at +%X leaves it" % (low, 4 * index))
    for name, count in COMPARED_AT_BOOT:
        if name in symbols:
            if words_at(original, symbols[name], count) != words_at(patched, symbols[name], count):
                problems.append("%s changed; oal42.c compares it at boot" % name)
    return problems


def section_index(module, rva):
    """1-based index of the section of module (r5900scan.PeModule) holding rva."""
    data = module.data
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    table = pe + 24 + optional_size
    for index in range(count):
        entry = table + 40 * index
        virtual_size, start = struct.unpack_from("<II", data, entry + 8)
        raw_size = struct.unpack_from("<I", data, entry + 16)[0]
        if start <= rva < start + max(virtual_size, raw_size):
            return index + 1
    return None


def update_rel(original_path, patched_path, rel_in, rel_out):
    """Write rel_out: rel_in (the linker's relocation list, which romimage of
    4.2 uses instead of the .reloc table) plus one JMPADDR line for each J the
    patch added, with the section its target lies in. Returns the count."""
    original = r5900scan.PeModule(original_path)
    patched = r5900scan.PeModule(patched_path)
    old = {rva for kind, rva, _ in original.relocations() if kind == 5}
    new = sorted(rva for kind, rva, _ in patched.relocations() if kind == 5 and rva not in old)
    lines = Path(rel_in).read_text(encoding="latin-1").splitlines()
    stamp = struct.unpack_from("<I", patched.data, struct.unpack_from("<I", patched.data, 0x3C)[0] + 8)[0]
    if not lines or not lines[0].startswith("Timestamp: %08X" % stamp):
        raise SystemExit("%s does not belong to %s" % (rel_in, patched_path))
    header = []
    entries = []
    for line in lines:
        fields = line.split()
        if len(fields) == 4 and len(fields[2]) == 8:
            entries.append((int(fields[2], 16), line))
        elif not entries:
            header.append(line)
    base = patched.image_base
    for rva in new:
        word = struct.unpack_from("<I", patched.data, patched.rva_to_offset(rva))[0]
        if word >> 26 not in (2, 3):
            raise SystemExit("%s: no J at %06X" % (patched_path, rva))
        target = ((base + rva + 4) & 0xF0000000) | ((word & 0x03FFFFFF) << 2)
        index = section_index(patched, target - base)
        if index is None:
            raise SystemExit("%s: J at %06X leaves the image" % (patched_path, rva))
        entries.append((rva, "0005 %04X %08X 00000000" % (index, rva)))
    entries.sort(key=lambda entry: entry[0])
    text = "\r\n".join(header + [line for _, line in entries]) + "\r\n"
    Path(rel_out).write_bytes(text.encode("latin-1"))
    return len(new)


def main():
    arguments = sys.argv[1:]
    rel_dir = None
    if "--rel" in arguments:
        at = arguments.index("--rel")
        rel_dir = Path(arguments[at + 1])
        del arguments[at:at + 2]
        sys.argv = [sys.argv[0]] + arguments
    code = r5900fix.main()
    if "--dry-run" in arguments:
        return code
    out_dir = Path(arguments[arguments.index("--out") + 1]) if "--out" in arguments else None
    inputs = []
    skip = False
    for argument in arguments:
        if skip:
            skip = False
            continue
        if argument in ("--out", "--report"):
            skip = True
            continue
        if argument.startswith("--"):
            continue
        path = Path(argument)
        inputs.extend(sorted(path.iterdir()) if path.is_dir() else [path])
    problems = []
    if out_dir:
        for original in inputs:
            patched = out_dir / original.name
            if original.name.lower() == "kern.exe" and patched.exists():
                problems += check_kernel(original, patched)
    if rel_dir and out_dir:
        total = 0
        originals = {path.name.lower(): path for path in inputs}
        for patched in sorted(out_dir.iterdir()):
            if patched.suffix.lower() not in (".exe", ".dll", ".cpl"):
                continue
            original = originals.get(patched.name.lower())
            rel_in = rel_dir / (patched.stem + ".rel")
            if original is None or not rel_in.exists():
                continue
            total += update_rel(original, patched, rel_in, out_dir / rel_in.name)
        print("r5900fix42: %d JMPADDR lines added to the .rel files" % total)
    for problem in problems:
        print("r5900fix42: " + problem)
    return 2 if problems else code


if __name__ == "__main__":
    sys.exit(main())
