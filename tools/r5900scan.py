#!/usr/bin/env python3
"""
r5900scan.py - check Windows CE MIPS modules for code the PS2's R5900 cannot
run as is.

Input: the PE modules of an image (nk.exe, coredll.dll, ... from the flat
release directory; pb-build.cmd copies them to out/ce/modules).

For every module it reports:
  * instructions the R5900 does not implement: LL/LLD/SC/SCD,
    DMULT/DMULTU/DDIV/DDIVU, VR4100 MADD16/DMADD16, MIPS16 JALX, COP1 and
    LDC1/SDC1 (the image uses software floating point), VR4100 power
    instructions;
  * CACHE instructions: the R5900 has its own cache op codes, so each one
    must come from code written for it (the PS2 OAL);
  * short loops hit by the R5900 short-loop erratum: a backward conditional
    branch that closes a loop without other branches or jumps, with something
    other than NOP in its delay slot, at most 6 instructions long, delay slot
    included ("strict"); binutils measures it so that 7 instructions also
    count, so those are listed as "border".

Code is taken from the function table (.pdata) and from the parts of .text
outside it that execution can reach: a recursive descent from the module's
entry point, its exports, the functions of .pdata, the targets of its j/jal
instructions (MIPS_JMPADDR relocations) and the pointers in its data
(HIGHLOW relocations) that lead to code-like instructions. What nothing
reaches is read-only data the linker merged into .text (strings, GUIDs,
tables), whose words may decode as anything. When the linker map of a module
is found (<name>.map next to the module or one folder up, as pb-build.cmd
leaves nk.map), the symbols it marks as functions are used instead.

Usage:
    python3 tools/r5900scan.py out/ce/modules           summary
    python3 tools/r5900scan.py out/ce/modules --list    every finding
"""
import argparse
import re
import struct
import sys
from collections import Counter
from pathlib import Path

JR_RA = 0x03E00008
PDATA_ENTRY_SIZE = 20          # MIPS: begin, end, handler, handler data, prolog end
STRICT_LOOP_LENGTH = 6
BORDER_LOOP_LENGTH = 7


class PeModule:
    """The parts of a MIPS PE image this scan needs."""

    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        if self.data[:2] != b"MZ":
            raise ValueError("not a PE file")
        pe_offset = struct.unpack_from("<I", self.data, 0x3C)[0]
        if self.data[pe_offset:pe_offset + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        self.machine, section_count = struct.unpack_from("<HH", self.data, pe_offset + 4)
        optional_size = struct.unpack_from("<H", self.data, pe_offset + 20)[0]
        optional = pe_offset + 24
        self.image_base = struct.unpack_from("<I", self.data, optional + 28)[0]
        self.sections = {}
        table = optional + optional_size
        for index in range(section_count):
            entry = table + index * 40
            name = self.data[entry:entry + 8].rstrip(b"\0").decode("ascii", "replace")
            virtual_size, rva, raw_size, raw_offset = struct.unpack_from("<IIII", self.data, entry + 8)
            self.sections[name] = (rva, virtual_size, raw_offset, raw_size)

        self.entry_rva = struct.unpack_from("<I", self.data, optional + 16)[0]
        directories = optional + 96
        self.export_directory = struct.unpack_from("<II", self.data, directories)
        self.reloc_directory = struct.unpack_from("<II", self.data, directories + 5 * 8)

    def section_bytes(self, name):
        rva, virtual_size, raw_offset, raw_size = self.sections[name]
        size = min(virtual_size, raw_size) if raw_size else virtual_size
        return self.data[raw_offset:raw_offset + size]

    def rva_to_offset(self, rva):
        for sec_rva, virtual_size, raw_offset, raw_size in self.sections.values():
            if sec_rva <= rva < sec_rva + raw_size:
                return raw_offset + rva - sec_rva
        return None

    def relocations(self):
        """[(type, rva, extra)] of the base relocation table. A HIGHADJ (4)
        entry is followed by the low half of its address, returned as extra."""
        result = []
        rva, size = self.reloc_directory
        offset = self.rva_to_offset(rva) if rva else None
        if offset is None:
            return result
        end = offset + size
        while offset + 8 <= end:
            page, block_size = struct.unpack_from("<II", self.data, offset)
            if block_size < 8:
                break
            count = (block_size - 8) // 2
            entries = struct.unpack_from(f"<{count}H", self.data, offset + 8)
            index = 0
            while index < count:
                entry = entries[index]
                kind = entry >> 12
                extra = None
                if kind == 4 and index + 1 < count:
                    extra = entries[index + 1]
                    index += 1
                if kind:
                    result.append((kind, page + (entry & 0xFFF), extra))
                index += 1
            offset += block_size
        return result

    def exports(self):
        """RVAs of the exported functions (forwarders left out)."""
        rva, size = self.export_directory
        offset = self.rva_to_offset(rva) if rva else None
        if offset is None:
            return []
        count, functions = struct.unpack_from("<I", self.data, offset + 20)[0], \
            struct.unpack_from("<I", self.data, offset + 28)[0]
        table = self.rva_to_offset(functions)
        result = []
        for index in range(count):
            target = struct.unpack_from("<I", self.data, table + 4 * index)[0]
            if target and not rva <= target < rva + size:
                result.append(target)
        return result


MAP_LINE = re.compile(r"^\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{8})\s+(f\s+)?(?:i\s+)?\S+\s*$")


def find_map(module_path):
    """The linker map of a module, if pb-build.cmd or the release folder left one."""
    for folder in (module_path.parent, module_path.parent.parent):
        candidate = folder / (module_path.stem + ".map")
        if candidate.is_file():
            return candidate
    return None


def map_function_spans(map_path, module):
    """(start, stop) .text offsets of the symbols the map marks as functions."""
    text_rva, text_size, _, _ = module.sections[".text"]
    symbols = []
    for line in map_path.read_text(errors="replace").splitlines():
        match = MAP_LINE.match(line)
        if match:
            offset = int(match.group(2), 16) - module.image_base - text_rva
            if 0 <= offset < text_size:
                symbols.append((offset, match.group(3) is not None))
    symbols.sort()
    spans = []
    for index, (offset, is_function) in enumerate(symbols):
        if is_function:
            stop = symbols[index + 1][0] if index + 1 < len(symbols) else text_size
            if stop > offset:
                spans.append((offset, stop))
    return spans


def jump_target(word, address):
    """Target of a J/JAL instruction at address."""
    return ((address + 4) & 0xF0000000) | ((word & 0x03FFFFFF) << 2)


def control_flow(word, address):
    """How execution leaves this instruction: ('next' | 'stop' | 'jump' |
    'branch' | 'call', target or None); the delay slot of the last four runs."""
    opcode = word >> 26
    funct = word & 0x3F
    if opcode == 0 and funct == 0x08:              # jr
        return "stop", None
    if opcode == 0 and funct == 0x09:              # jalr returns
        return "call", None
    if opcode == 0x02:
        return "jump", jump_target(word, address)
    if opcode == 0x03:
        return "call", jump_target(word, address)
    if opcode == 0x10 and (word & 0x01FFFFFF) == 0x18:   # eret
        return "stop", None
    found = branch(word, address)
    if found:
        target, conditional = found
        return ("branch" if conditional else "jump"), target
    return "next", None


def looks_like_code(module, address, limit=64):
    """A data pointer into .text leads to code if decoding straight on from
    there reaches a JR (a return or an import thunk's jump) before anything
    the module's code never contains: an instruction the R5900 lacks, a
    coprocessor 2 instruction or a branch out of .text. Tables of pointers
    and numbers decode as branches easily, but rarely as a JR."""
    base = module.image_base
    text_rva = module.sections[".text"][0]
    code = module.section_bytes(".text")
    low = base + text_rva
    high = low + len(code)
    offset = address - low
    for step in range(limit):
        if offset < 0 or offset + 4 > len(code):
            return False
        word = struct.unpack_from("<I", code, offset)[0]
        name = unsupported(word)
        if (name and not name.startswith("cache")) or word >> 26 == 0x12:
            return False
        kind, target = control_flow(word, address + 4 * step)
        if kind == "stop":
            # a JR through a real register (not $zero)
            return (word >> 26) == 0 and (word & 0x3F) == 0x08 and (word >> 21) & 0x1F != 0
        if target is not None and not low <= target < high:
            return False
        if kind == "jump":
            return False
        offset += 4
    return False


def plausible(word):
    """An instruction the Microsoft compiler emits for this code: integer ALU,
    loads and stores, branches and jumps, CACHE/PREF. Text, numbers and
    tables decode into the rest (coprocessors, MMI, 64-bit and odd opcodes)."""
    if word == 0:
        return True
    opcode = word >> 26
    rt = (word >> 16) & 0x1F
    funct = word & 0x3F
    if opcode == 0:
        return funct in (0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
                         0x0F, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1A, 0x1B,
                         0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2A, 0x2B)
    if opcode == 0x01:
        return rt in (0x00, 0x01, 0x02, 0x03, 0x10, 0x11)
    return opcode in (0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
                      0x0E, 0x0F, 0x14, 0x15, 0x16, 0x17, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25,
                      0x26, 0x28, 0x29, 0x2A, 0x2B, 0x2E, 0x2F, 0x33)


def walk(code, low, high, entries, visited, limit=None, check=False):
    """Recursive descent from entries; adds what it reaches to visited and
    returns it. With check, gives up (returns None, visited unchanged) at the
    first implausible instruction or branch out of .text, or after limit
    instructions; a walk without any JR is not accepted either."""
    seen = set()
    returns = 0
    stack = [address for address in entries if low <= address < high and address & 3 == 0]
    while stack:
        address = stack.pop()
        while low <= address < high and address not in visited and address not in seen:
            word = struct.unpack_from("<I", code, address - low)[0]
            if check and not plausible(word):
                return None
            seen.add(address)
            if limit is not None and len(seen) > limit:
                return None
            kind, target = control_flow(word, address)
            if kind == "next":
                address += 4
                continue
            if address + 4 < high:
                if check and not plausible(struct.unpack_from("<I", code, address + 4 - low)[0]):
                    return None
                seen.add(address + 4)                 # the delay slot
            if target is not None:
                if low <= target < high:
                    stack.append(target)
                elif check:
                    return None
            if kind == "stop":
                returns += 1
                break
            if kind == "jump":
                break
            address += 8
    if check and returns == 0:
        return None
    visited |= seen
    return seen


def reachable_code(module, data_pointers=True):
    """Set of .text offsets execution can reach, by recursive descent from
    the functions of .pdata, the entry point, the exports that look like code
    (some exports are data) and the targets of J/JAL (the linker marks those
    with MIPS_JMPADDR relocations, which data never has). With data_pointers
    (the default) also from the addresses the module takes of its own code,
    each kept only if all it reaches is plausible code (see below)."""
    base = module.image_base
    text_rva = module.sections[".text"][0]
    code = module.section_bytes(".text")
    low = base + text_rva
    high = low + (len(code) & ~3)

    entries = set()
    if module.entry_rva:
        entries.add(base + module.entry_rva)
    if ".pdata" in module.sections:
        pdata = module.section_bytes(".pdata")
        for offset in range(0, len(pdata) - PDATA_ENTRY_SIZE + 1, PDATA_ENTRY_SIZE):
            begin = struct.unpack_from("<I", pdata, offset)[0]
            if begin:
                entries.add(begin)
    for rva in module.exports():
        address = base + rva
        if address in entries or (low <= address < high and looks_like_code(module, address)):
            entries.add(address)
    relocations = module.relocations()
    for kind, rva, _ in relocations:
        if kind == 5 and text_rva <= rva < text_rva + len(code) - 3:
            word = struct.unpack_from("<I", code, rva - text_rva)[0]
            entries.add(jump_target(word, base + rva))
    visited = set()
    walk(code, low, high, entries, visited)
    if not data_pointers:
        return {address - low for address in visited}

    # Addresses the module takes of its own code: pointers in its data
    # (HIGHLOW) and LUI/ADDIU pairs in its code (HIGHADJ carries the low half).
    # Most point at data, so each one is walked on its own and kept only if
    # everything it reaches is plausible code.
    pdata_rva, pdata_size = (module.sections[".pdata"][:2] if ".pdata" in module.sections else (0, 0))
    candidates = set()
    for kind, rva, extra in relocations:
        offset = module.rva_to_offset(rva)
        if offset is None or offset + 4 > len(module.data):
            continue
        if kind == 3 and not pdata_rva <= rva < pdata_rva + pdata_size:
            candidates.add(struct.unpack_from("<I", module.data, offset)[0])
        elif kind == 4 and extra is not None and (base + rva) in visited:
            high_half = struct.unpack_from("<I", module.data, offset)[0] & 0xFFFF
            low_half = extra - 0x10000 if extra & 0x8000 else extra
            candidates.add(((high_half << 16) + low_half) & 0xFFFFFFFF)
    for address in sorted(candidates):
        if low <= address < high and address & 3 == 0 and address not in visited:
            walk(code, low, high, [address], visited, limit=20000, check=True)
    return {address - low for address in visited}


def code_ranges(module, function_spans=None, data_pointers=True):
    """Function ranges from .pdata plus the reachable code outside them (or,
    with a linker map, the symbols it marks as functions), as .text offsets."""
    text_rva, text_size, _, _ = module.sections[".text"]
    code = module.section_bytes(".text")
    covered = bytearray(len(code))
    ranges = []
    if ".pdata" in module.sections:
        pdata = module.section_bytes(".pdata")
        for offset in range(0, len(pdata) - PDATA_ENTRY_SIZE + 1, PDATA_ENTRY_SIZE):
            begin, end = struct.unpack_from("<II", pdata, offset)
            start = begin - module.image_base - text_rva
            stop = end - module.image_base - text_rva
            if begin and 0 <= start < stop <= len(code):
                ranges.append((start, stop, "function"))
                covered[start:stop] = b"\1" * (stop - start)

    if function_spans is not None:
        for span_start, span_stop in function_spans:
            offset = span_start & ~3
            while offset < span_stop:
                if covered[offset]:
                    offset += 4
                    continue
                start = offset
                while offset < span_stop and not covered[offset]:
                    offset += 4
                ranges.append((start, min(offset, span_stop) & ~3, "asm"))
        return sorted(ranges)

    reachable = reachable_code(module, data_pointers)
    start = None
    for offset in range(0, len(code) - 3, 4):
        inside = offset in reachable and not covered[offset]
        if inside and start is None:
            start = offset
        if not inside and start is not None:
            ranges.append((start, offset, "asm"))
            start = None
    if start is not None:
        ranges.append((start, len(code) & ~3, "asm"))
    return sorted(ranges)


def unsupported(word):
    """Name of an instruction the R5900 lacks, 'cache ..' for CACHE, else None."""
    opcode = word >> 26
    rs = (word >> 21) & 0x1F
    funct = word & 0x3F
    if opcode in (0x30, 0x34, 0x38, 0x3C):
        return {0x30: "ll", 0x34: "lld", 0x38: "sc", 0x3C: "scd"}[opcode]
    if opcode == 0x00 and funct in (0x1C, 0x1D, 0x1E, 0x1F):
        return {0x1C: "dmult", 0x1D: "dmultu", 0x1E: "ddiv", 0x1F: "ddivu"}[funct]
    if opcode == 0x00 and funct in (0x28, 0x29):
        return {0x28: "madd16", 0x29: "dmadd16"}[funct]
    if opcode == 0x1D:
        return "jalx"
    if opcode == 0x11:
        return "cop1"
    if opcode in (0x31, 0x35, 0x39, 0x3D):
        return {0x31: "lwc1", 0x35: "ldc1", 0x39: "swc1", 0x3D: "sdc1"}[opcode]
    if opcode == 0x10 and rs == 0x10 and funct in (0x21, 0x22, 0x23):
        return {0x21: "standby", 0x22: "suspend", 0x23: "hibernate"}[funct]
    if opcode == 0x2F:
        return "cache 0x%02X" % ((word >> 16) & 0x1F)
    return None


def branch(word, address):
    """(target, conditional) for a PC-relative branch, else None."""
    opcode = word >> 26
    rs = (word >> 21) & 0x1F
    rt = (word >> 16) & 0x1F
    offset = word & 0xFFFF
    if offset & 0x8000:
        offset -= 0x10000
    target = (address + 4 + (offset << 2)) & 0xFFFFFFFF
    if opcode in (0x04, 0x05, 0x06, 0x07, 0x14, 0x15, 0x16, 0x17):
        return target, not (opcode == 0x04 and rs == 0 and rt == 0)
    if opcode == 0x01 and rt in (0x00, 0x01, 0x02, 0x03, 0x10, 0x11, 0x12, 0x13):
        return target, not (rs == 0 and rt in (0x01, 0x11))
    if opcode == 0x11 and rs == 0x08:
        return target, True
    return None


def is_jump(word):
    opcode = word >> 26
    funct = word & 0x3F
    if opcode in (0x02, 0x03) or (opcode == 0 and funct in (0x08, 0x09)):
        return True
    return branch(word, 0) is not None


def scan(module, function_spans=None, data_pointers=True):
    text_rva = module.sections[".text"][0]
    code = module.section_bytes(".text")
    instructions = []
    loops = []
    for start, stop, kind in code_ranges(module, function_spans, data_pointers):
        for offset in range(start, stop - 3, 4):
            word = struct.unpack_from("<I", code, offset)[0]
            rva = text_rva + offset
            name = unsupported(word)
            if name:
                instructions.append((rva, word, name, kind))
            found = branch(word, rva)
            if not found or offset + 8 > stop:
                continue
            target, conditional = found
            if not conditional or target > rva:
                continue
            target_offset = target - text_rva
            length = (offset - target_offset) // 4 + 2
            if length > BORDER_LOOP_LENGTH or target_offset < start:
                continue
            body = struct.unpack_from(f"<{(offset - target_offset) // 4}I", code, target_offset)
            if any(is_jump(w) for w in body):
                continue
            delay_slot = struct.unpack_from("<I", code, offset + 4)[0]
            if delay_slot == 0:
                continue
            loops.append((target, rva, length, kind))
    return instructions, loops


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("paths", nargs="+", help="PE modules or folders with them")
    parser.add_argument("--list", action="store_true", help="list every finding")
    arguments = parser.parse_args()

    files = []
    for path in map(Path, arguments.paths):
        if path.is_dir():
            files += sorted(p for p in path.iterdir() if p.suffix.lower() in (".exe", ".dll", ".cpl", ".acm"))
        else:
            files.append(path)
    if not files:
        sys.exit("no modules found")

    print(f"{'module':16s} {'code bytes':>10s}  {'unsupported':>11s}  {'cache':>5s}  "
          f"{'loops <=6':>9s}  {'loops 7':>7s}  map")
    total_unsupported = 0
    total_loops = Counter()
    details = []
    for path in files:
        try:
            module = PeModule(path)
        except (ValueError, OSError, struct.error, KeyError) as error:
            print(f"{path.name:16s} skipped: {error}")
            continue
        if module.machine != 0x166:
            print(f"{path.name:16s} skipped: machine 0x{module.machine:X} is not MIPS R4000")
            continue
        map_path = find_map(path)
        spans = map_function_spans(map_path, module) if map_path else None
        instructions, loops = scan(module, spans)
        code_bytes = sum(stop - start for start, stop, _ in code_ranges(module, spans))
        bad = [i for i in instructions if not i[2].startswith("cache")]
        cache = [i for i in instructions if i[2].startswith("cache")]
        strict = [l for l in loops if l[2] <= STRICT_LOOP_LENGTH]
        border = [l for l in loops if l[2] > STRICT_LOOP_LENGTH]
        total_unsupported += len(bad)
        total_loops["strict"] += len(strict)
        total_loops["border"] += len(border)
        print(f"{path.name:16s} {code_bytes:10d}  {len(bad):11d}  {len(cache):5d}  "
              f"{len(strict):9d}  {len(border):7d}  {map_path.name if map_path else '-'}")
        for rva, word, name, kind in instructions:
            details.append(f"{path.name}: rva {rva:06X} {word:08X} {name} ({kind})")
        for target, rva, length, kind in loops:
            details.append(f"{path.name}: loop rva {target:06X}-{rva + 4:06X}, "
                           f"{length} instructions ({kind})")

    print(f"\nunsupported instructions: {total_unsupported}; "
          f"short loops: {total_loops['strict']} (<= {STRICT_LOOP_LENGTH}) "
          f"+ {total_loops['border']} ({BORDER_LOOP_LENGTH} instructions)")
    if arguments.list and details:
        print()
        print("\n".join(details))
    return 1 if total_unsupported else 0


if __name__ == "__main__":
    sys.exit(main())
