#!/usr/bin/env python3
"""
r5900fix.py - work around the R5900 short-loop erratum in Windows CE PE
modules, before makeimg puts them into the image.

The R5900 may run a loop of six instructions or fewer (seven as binutils
counts them) the wrong number of times when the branch that closes it has
something other than a NOP in its delay slot. The cure is a NOP in that
delay slot. The Microsoft compiler of 2000 knows nothing about it, so the
loops r5900scan.py finds in the reachable code are rewritten:

A  Branch-likely loops (BEQL, BNEL, ...): the compiler filled the delay
   slot with a copy of the instruction just before the branch target. The
   branch becomes the plain branch to that instruction, with a NOP in the
   delay slot: one instruction longer, the same behaviour, done in place.

B  Plain branches whose delay slot instruction D does not change the
   registers the branch compares: the branch becomes "b stub" and D stays
   in its delay slot, where it still runs right after the loop body. The
   stub compares again, now with a NOP in the delay slot:
        stub:  B'    same condition -> loop start  (-> back if out of reach)
               nop
               b     after the loop                (j if out of reach)
               nop
       [back:  j     loop start
               nop]

C  Plain branches whose D changes those registers (and branch-likely loops
   of the other kind): the branch becomes "b stub" with a NOP, and D moves
   into the stub, on the paths where it ran before:
        stub:  B'    same condition -> taken
               nop
               b     after the loop
               D                                   (not for branch-likely)
        taken: D
               b     loop start
               nop

Stubs go into the slack between the end of .text and the next section when
they fit there, else into a new section .r5900 at the end of the image. A J
instruction gets a MIPS_JMPADDR base relocation, so romimage can move the
module; the relocation table grows at the end of the image. Every word that
changes is checked first: the expected instruction is there, no relocation
applies to it, and it is not one the PS2 OAL patches at run time (nk.exe).

Running it again on a patched module finds no short loops and changes
nothing.

The kernel (nk.exe, the module with a linker map) also gets the SYNC.P the
R5900 needs after MTC0 and the TLB instructions (r5900cop0.py): NOPs become
SYNC.P where they can, short runs of instructions shift into a neighbouring
NOP, and the rest go through stubs like the ones above. The finished module
is analysed again; a hazard left open is reported.

Usage:
    python3 tools/r5900fix.py MODULE_OR_DIR... [--out DIR] [--report FILE] [--dry-run]
"""
import argparse
import bisect
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import r5900cop0  # noqa: E402
import r5900scan  # noqa: E402

NOP = 0x00000000
SECTION_HEADER_SIZE = 40
CODE_SECTION_FLAGS = 0x60000020        # CNT_CODE | MEM_EXECUTE | MEM_READ
REL_ABSOLUTE = 0
REL_JMPADDR = 5
DEBUG_DIRECTORY = 6
BASERELOC_DIRECTORY = 5
DEBUG_ENTRY_SIZE = 28

# nk.exe: code the OAL rewrites at boot (oalpatch.c) or the kernel copies
# elsewhere, as (symbol, first offset, end offset); never touched here.
PROTECTED = [("KernelStart", 0xB0, 0x150), ("TLBMissHandler", 0x0, 0x200),
             ("GeneralException", 0x0, 0x600)]

# nk.exe words oalpatch.c compares and rewrites at boot: never changed or moved.
OAL_PATCHED_WORDS = [("KernelStart", (0x0BC, 0x104, 0x110, 0x134, 0x140)),
                     ("GeneralException", (0x4FC, 0x500, 0x504, 0x508, 0x50C))]
# Code that never runs in place once the OAL patches are in: the refill
# handler (copied to 0x80000000, where it starts with a jump to the OAL's)
# and the R4100 TLB write the OAL jumps over (symbol, first offset, end
# symbol or offset). Left alone and left out of the analysis.
DEAD_CODE = [("TLBMissHandler", 0x0, "TLBMissHandler_End"),
             ("GeneralException", 0x504, 0x51C)]
GE_TLB_WRITE_OFFSET = 0x4FC         # oalpatch.c: j PS2TlbWriteIndexed; nop

LIKELY_TO_PLAIN = {0x14: 0x04, 0x15: 0x05, 0x16: 0x06, 0x17: 0x07}
REGIMM_LIKELY_TO_PLAIN = {0x02: 0x00, 0x03: 0x01}


def align_up(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def written_register(word):
    """General register an instruction writes, or None (approximate, for the
    instructions found in delay slots: ALU, loads, LUI, MFC0)."""
    opcode = word >> 26
    rs = (word >> 21) & 0x1F
    rt = (word >> 16) & 0x1F
    rd = (word >> 11) & 0x1F
    funct = word & 0x3F
    if opcode == 0:
        if funct in (0x08, 0x0C, 0x0D, 0x0F, 0x11, 0x13, 0x1A, 0x1B):
            return None                     # jr, syscall, break, sync, mthi/lo, div(u)
        return rd
    if opcode == 0x1C:
        return rd
    if opcode in (0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x18, 0x19):
        return rt
    if opcode in (0x1A, 0x1B, 0x1E, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x37):
        return rt
    if opcode == 0x10 and rs in (0x00, 0x01):
        return rt
    return None


def decode_branch(word):
    """(likely, plain opcode word without offset, registers read) for the
    conditional branches a loop may end with, else None."""
    opcode = word >> 26
    rs = (word >> 21) & 0x1F
    rt = (word >> 16) & 0x1F
    if opcode in (0x04, 0x05):
        return False, word & 0xFFFF0000, {rs, rt} - {0}
    if opcode in (0x06, 0x07):
        return False, word & 0xFFFF0000, {rs} - {0}
    if opcode in LIKELY_TO_PLAIN:
        plain = (word & 0x03FF0000) | (LIKELY_TO_PLAIN[opcode] << 26)
        return True, plain, ({rs, rt} if opcode in (0x14, 0x15) else {rs}) - {0}
    if opcode == 0x01 and rt in (0x00, 0x01):
        return False, word & 0xFFFF0000, {rs} - {0}
    if opcode == 0x01 and rt in REGIMM_LIKELY_TO_PLAIN:
        plain = (word & 0xFFE00000) | (REGIMM_LIKELY_TO_PLAIN[rt] << 16)
        return True, plain, {rs} - {0}
    return None


class PeImage:
    """A MIPS PE file as a mutable byte array, with what the patch changes."""

    def __init__(self, data):
        self.data = bytearray(data)
        self.pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        self.optional = self.pe + 24
        self.image_base = self.u32(self.optional + 28)
        self.section_alignment = self.u32(self.optional + 32)
        self.file_alignment = self.u32(self.optional + 36)

    def u16(self, offset):
        return struct.unpack_from("<H", self.data, offset)[0]

    def u32(self, offset):
        return struct.unpack_from("<I", self.data, offset)[0]

    def put32(self, offset, value):
        struct.pack_into("<I", self.data, offset, value & 0xFFFFFFFF)

    @property
    def section_count(self):
        return self.u16(self.pe + 6)

    @property
    def section_table(self):
        return self.optional + self.u16(self.pe + 20)

    def sections(self):
        """[(name, header offset, rva, virtual size, raw offset, raw size)]."""
        result = []
        for index in range(self.section_count):
            header = self.section_table + index * SECTION_HEADER_SIZE
            name = bytes(self.data[header:header + 8]).rstrip(b"\0").decode("ascii", "replace")
            virtual_size, rva, raw_size, raw_offset = struct.unpack_from("<IIII", self.data, header + 8)
            result.append((name, header, rva, virtual_size, raw_offset, raw_size))
        return result

    def section(self, name):
        for entry in self.sections():
            if entry[0] == name:
                return entry
        return None

    def directory(self, index):
        return struct.unpack_from("<II", self.data, self.optional + 96 + 8 * index)

    def set_directory(self, index, rva, size):
        struct.pack_into("<II", self.data, self.optional + 96 + 8 * index, rva, size)

    def offset_of(self, rva):
        for name, header, sec_rva, virtual_size, raw_offset, raw_size in self.sections():
            if sec_rva <= rva < sec_rva + raw_size:
                return raw_offset + rva - sec_rva
        raise ValueError(f"RVA {rva:#x} is not in the file")

    def word(self, rva):
        return self.u32(self.offset_of(rva))

    def set_word(self, rva, value):
        self.put32(self.offset_of(rva), value)

    def image_end(self):
        return max(align_up(rva + max(virtual_size, raw_size), self.section_alignment)
                   for _, _, rva, virtual_size, _, raw_size in self.sections())

    def insert(self, offset, count):
        """Insert count zero bytes at file offset; move what points behind it."""
        self.data[offset:offset] = bytes(count)
        for name, header, rva, virtual_size, raw_offset, raw_size in self.sections():
            if raw_offset >= offset and raw_size:
                self.put32(header + 20, raw_offset + count)
        debug_rva, debug_size = self.directory(DEBUG_DIRECTORY)
        if debug_rva:
            for entry in range(debug_size // DEBUG_ENTRY_SIZE):
                where = self.offset_of(debug_rva + entry * DEBUG_ENTRY_SIZE) + 24
                pointer = self.u32(where)
                if pointer >= offset:
                    self.put32(where, pointer + count)
        symbols = self.u32(self.pe + 12)
        if symbols >= offset:
            self.put32(self.pe + 12, symbols + count)

    def grow_section(self, name, new_virtual_size):
        """Make a section larger in memory and in the file (it must not run
        into the next section's RVA)."""
        _, header, rva, virtual_size, raw_offset, raw_size = self.section(name)
        new_raw = align_up(new_virtual_size, self.file_alignment)
        if new_raw > raw_size:
            self.insert(raw_offset + raw_size, new_raw - raw_size)
            self.put32(header + 16, new_raw)
            if self.u32(header + 36) & 0x20:
                self.put32(self.optional + 4, self.u32(self.optional + 4) + new_raw - raw_size)
        self.put32(header + 8, max(new_virtual_size, virtual_size))
        self.put32(self.optional + 56, self.image_end())

    def add_section(self, name, payload, flags):
        """Append a section at the end of the image and of the file."""
        table_end = self.section_table + self.section_count * SECTION_HEADER_SIZE
        first_raw = min(raw for _, _, _, _, raw, size in self.sections() if size)
        if table_end + SECTION_HEADER_SIZE > min(first_raw, self.u32(self.optional + 60)):
            raise ValueError("no room for another section header")
        rva = self.image_end()
        raw_size = align_up(len(payload), self.file_alignment)
        raw_offset = align_up(len(self.data), self.file_alignment)
        self.data.extend(bytes(raw_offset - len(self.data)))
        self.data.extend(payload)
        self.data.extend(bytes(raw_size - len(payload)))
        header = bytearray(SECTION_HEADER_SIZE)
        header[0:8] = name.encode("ascii").ljust(8, b"\0")
        struct.pack_into("<IIII", header, 8, len(payload), rva, raw_size, raw_offset)
        struct.pack_into("<I", header, 36, flags)
        self.data[table_end:table_end + SECTION_HEADER_SIZE] = header
        struct.pack_into("<H", self.data, self.pe + 6, self.section_count + 1)
        if flags & 0x20:
            self.put32(self.optional + 4, self.u32(self.optional + 4) + raw_size)
        self.put32(self.optional + 56, self.image_end())
        return rva

    def relocation_table(self):
        rva, size = self.directory(BASERELOC_DIRECTORY)
        if not rva:
            return b""
        return bytes(self.data[self.offset_of(rva):self.offset_of(rva) + size])

    @property
    def relocations_stripped(self):
        """IMAGE_FILE_RELOCS_STRIPPED: the image only runs at its base (every
        EXE here but nk.exe: each process sees its EXE at 0x10000)."""
        return bool(self.u16(self.pe + 22) & 0x0001)

    def extend_relocations(self, entries):
        """Add base relocations [(type, rva)] in new blocks after the table.
        An image without relocations runs at its base, where every J built
        here is already right; adding a table would let romimage move it."""
        if not entries or self.relocations_stripped:
            return
        pages = {}
        for kind, rva in entries:
            pages.setdefault(rva & ~0xFFF, []).append((kind << 12) | (rva & 0xFFF))
        blocks = bytearray()
        for page in sorted(pages):
            items = sorted(pages[page])
            if len(items) % 2:
                items.append(REL_ABSOLUTE)
            blocks += struct.pack("<II", page, 8 + 2 * len(items))
            blocks += struct.pack(f"<{len(items)}H", *items)
        table = self.relocation_table() + bytes(blocks)

        reloc = self.section(".reloc")
        last = max(self.sections(), key=lambda entry: entry[2])
        if reloc is not None and reloc[0] == last[0] and reloc[2] == last[2] \
                and self.directory(BASERELOC_DIRECTORY)[0] == reloc[2]:
            self.grow_section(".reloc", len(table))
            self.data[reloc[4]:reloc[4] + len(table)] = table
        else:
            # The table moves to a new .reloc at the end; the old copy stays,
            # renamed and unused (still discardable, so romimage drops it).
            if reloc is not None:
                self.data[reloc[1]:reloc[1] + 8] = b".oldrel\0"
            flags = 0x42000040                      # INITIALIZED_DATA | DISCARDABLE | READ
            rva = self.add_section(".reloc", table, flags)
            self.set_directory(BASERELOC_DIRECTORY, rva, len(table))
            return
        self.set_directory(BASERELOC_DIRECTORY, reloc[2], len(table))


def branch_word(opcode_word, source, target):
    """A conditional branch (opcode, registers in opcode_word) from source to target, or None."""
    offset = (target - (source + 4)) // 4
    if not -0x8000 <= offset <= 0x7FFF:
        return None
    return (opcode_word & 0xFFFF0000) | (offset & 0xFFFF)


def b_word(source, target):
    return branch_word(0x10000000, source, target)        # beq $0, $0


def j_word(source, target):
    if (source + 4) & 0xF0000000 != target & 0xF0000000:
        raise ValueError(f"J from {source:#x} cannot reach {target:#x}")
    return 0x08000000 | ((target >> 2) & 0x03FFFFFF)


class Patch:
    def __init__(self, module_path):
        self.path = Path(module_path)
        self.module = r5900scan.PeModule(self.path)
        self.image = PeImage(self.path.read_bytes())
        self.notes = []
        self.counts = {"A": 0, "B": 0, "C": 0, "sync": 0, "c0stub": 0, "skipped": 0}
        self.placement = "in place"
        self.cop0 = None

    def symbols(self):
        """{name: address} from the module's linker map (empty without one)."""
        map_path = r5900scan.find_map(self.path)
        symbols = {}
        if map_path:
            for line in map_path.read_text(errors="replace").splitlines():
                match = r5900scan.MAP_LINE.match(line)
                if match:
                    symbols[match.group(1).lstrip("_")] = int(match.group(2), 16)
        return symbols

    def protected_ranges(self):
        symbols = self.symbols()
        ranges = []
        for name, first, end in PROTECTED:
            if name in symbols:
                ranges.append((symbols[name] + first, symbols[name] + end))
        return ranges

    def plan_loops(self, loops):
        module = self.module
        image = self.image
        base = module.image_base
        relocated = {rva for _, rva, _ in module.relocations()}
        protected = self.protected_ranges()
        text_rva = image.section(".text")[2]
        plans = []
        for target, rva, length, kind in loops:
            va = base + rva
            if any(low <= va + delta < high for low, high in protected for delta in (0, 4)) or \
                    any(low <= base + target < high for low, high in protected):
                self.note(rva, "skipped: code the OAL patches or the kernel copies")
                continue
            if rva in relocated or rva + 4 in relocated:
                self.note(rva, "skipped: a relocation applies to the branch or its delay slot")
                continue
            branch = image.word(rva)
            delay = image.word(rva + 4)
            decoded = decode_branch(branch)
            if decoded is None:
                self.note(rva, f"skipped: branch {branch:08X} not handled")
                continue
            likely, plain, reads = decoded
            plan = {"target": target, "rva": rva, "plain": plain, "delay": delay, "likely": likely}
            if likely and target - 4 >= text_rva and image.word(target - 4) == delay:
                plan["kind"] = "A"
            elif not likely and written_register(delay) not in reads:
                plan["kind"] = "B"
            else:
                plan["kind"] = "C"
            plans.append(plan)
        return plans

    def plan_cop0(self, spans, plans):
        """The SYNC.P the kernel's COP0 code needs (r5900cop0.py), planned on
        the words as the loop rewrite leaves them."""
        module = self.module
        base = module.image_base
        symbols = self.symbols()
        low = base + module.sections[".text"][0]
        code = set()
        for start, stop, _ in r5900scan.code_ranges(module, spans):
            code.update(range(low + start, low + stop, 4))

        frozen = set()
        targets = set()
        for plan in plans:                          # what the loop rewrite changes or enters
            frozen.update((base + plan["rva"], base + plan["rva"] + 4))
            if plan["kind"] == "A":
                targets.add(base + plan["target"] - 4)
            else:
                targets.update((base + plan["target"], base + plan["rva"] + 8))
        for name, offsets in OAL_PATCHED_WORDS:
            if name in symbols:
                frozen.update(symbols[name] + offset for offset in offsets)
        dead_ranges = []
        for name, first, end in DEAD_CODE:
            if name in symbols:
                stop = symbols.get(end) if isinstance(end, str) else symbols[name] + end
                if stop:
                    dead_ranges.append((symbols[name] + first, stop))
                    frozen.update(range(symbols[name] + first, stop, 4))
        runtime = {}
        if "GeneralException" in symbols and "PS2TlbWriteIndexed" in symbols:
            jump = symbols["GeneralException"] + GE_TLB_WRITE_OFFSET
            runtime[jump] = r5900cop0.encode_j(0x02, jump, symbols["PS2TlbWriteIndexed"])
            runtime[jump + 4] = NOP

        image = self.image

        def read(address):
            try:
                return image.word(address - base)
            except ValueError:
                return 0                            # outside the file: never code

        view = r5900cop0.CodeView(read, code,
                                  r5900cop0.entry_points(module, code) | targets,
                                  {base + rva for _, rva, _ in module.relocations()},
                                  frozen, runtime)
        planner = r5900cop0.Planner(view, dead_ranges).run()
        self.cop0 = {"planner": planner, "code": code, "runtime": runtime,
                     "dead_ranges": dead_ranges}
        for site, consumers in planner.left:
            where = ", ".join(f"{address:08X} ({reason})" for address, reason in consumers)
            self.note(site.address - base, f"COP0 hazard not fixed: {site.describe()}, needed at {where}")
        return planner

    def run(self, dry_run=False):
        module = self.module
        image = self.image
        base = module.image_base
        map_path = r5900scan.find_map(self.path)
        spans = r5900scan.map_function_spans(map_path, module) if map_path else None
        _, loops = r5900scan.scan(module, spans)
        plans = self.plan_loops(loops)
        planner = self.plan_cop0(spans, plans) if map_path else None
        cop0_stubs = planner.stubs if planner else []
        cop0_edits = {address: word for address, word in planner.view.edits.items()
                      if word != r5900cop0.PLACEHOLDER_BRANCH} if planner else {}
        if not plans and not cop0_edits and not cop0_stubs:
            return False

        _, _, text_rva, text_vsize, _, _ = image.section(".text")
        # Stub space: the slack after .text if everything fits, else a new section.
        stub_words = sum({"A": 0, "B": 6, "C": 7}[plan["kind"]] for plan in plans) + \
            sum(stub.size() for stub in cop0_stubs)
        next_rva = min((entry[2] for entry in image.sections() if entry[2] > text_rva), default=None)
        stub_start = align_up(text_rva + text_vsize, 16)
        in_slack = next_rva is not None and stub_start + 4 * stub_words <= next_rva
        if not in_slack and stub_words:
            stub_start = image.image_end()          # where add_section will put it

        stubs = []
        new_relocations = []
        position = stub_start

        def transfer(source, target, words, relocations):
            """Unconditional transfer from source to target: B if in reach, else J."""
            word = b_word(base + source, base + target)
            if word is None:
                word = j_word(base + source, base + target)
                relocations.append((REL_JMPADDR, source))
            words.append(word)

        for plan in plans:
            kind, target, rva = plan["kind"], plan["target"], plan["rva"]
            plain, delay, likely = plan["plain"], plan["delay"], plan["likely"]
            after = rva + 8
            if kind == "A":
                word = branch_word(plain, base + rva, base + target - 4)
                if not dry_run:
                    image.set_word(rva, word)
                    image.set_word(rva + 4, NOP)
                self.counts["A"] += 1
                continue

            words = []
            stub = position
            if kind == "B":
                direct = branch_word(plain, base + stub, base + target)
                if direct is not None:
                    words += [direct, NOP]
                    transfer(stub + 8, after, words, new_relocations)
                    words.append(NOP)
                else:
                    words += [branch_word(plain, base + stub, base + stub + 16), NOP]
                    transfer(stub + 8, after, words, new_relocations)
                    words.append(NOP)
                    transfer(stub + 16, target, words, new_relocations)
                    words.append(NOP)
                entry_delay = None                  # D stays in its delay slot
            else:
                # B' -> taken; nop; b after; D (not for branch-likely); taken: D; b loop; nop
                words += [branch_word(plain, base + stub, base + stub + 16), NOP]
                transfer(stub + 8, after, words, new_relocations)
                words.append(NOP if likely else delay)
                words.append(delay)
                transfer(stub + 20, target, words, new_relocations)
                words.append(NOP)
                entry_delay = NOP
            stubs.append((stub, words))
            position = stub + 4 * len(words)

            entry = b_word(base + rva, base + stub)
            if entry is None:
                entry = j_word(base + rva, base + stub)
                new_relocations.append((REL_JMPADDR, rva))
            if not dry_run:
                image.set_word(rva, entry)
                if entry_delay is not None:
                    image.set_word(rva + 4, entry_delay)
            self.counts[kind] += 1

        # COP0: SYNC.P in place, then the stubs after the loop stubs.
        for stub in cop0_stubs:
            words, relocations, edits = r5900cop0.build_stub(stub, base + position)
            stubs.append((position, words))
            new_relocations += [(kind, address - base) for kind, address in relocations]
            cop0_edits.update(edits)
            position += 4 * len(words)
        if planner:
            self.counts["sync"] = planner.counts["nop"] + planner.counts["down"] + planner.counts["up"]
            self.counts["c0stub"] = planner.counts["slot"] + planner.counts["stub"]
        if position > stub_start + 4 * stub_words:
            raise AssertionError("the stubs outgrew the space planned for them")

        if dry_run:
            self.placement = ("slack" if in_slack else "section") if stubs else "in place"
            return True

        for address, word in cop0_edits.items():
            image.set_word(address - base, word)
        if stubs:
            payload = bytearray()
            for stub, words in stubs:
                payload += struct.pack(f"<{len(words)}I", *words)
            if in_slack:
                image.grow_section(".text", stub_start + len(payload) - text_rva)
                offset = image.offset_of(stub_start)
                image.data[offset:offset + len(payload)] = payload
            else:
                rva = image.add_section(".r5900", bytes(payload), CODE_SECTION_FLAGS)
                if rva != stub_start:
                    raise AssertionError("the stub section moved")
        image.extend_relocations(new_relocations)
        self.placement = ("slack" if in_slack else "section") if stubs else "in place"
        if planner:
            self.check_cop0(stubs)
        return True

    def check_cop0(self, stubs):
        """Analyse the finished module again, stubs included."""
        base = self.module.image_base
        planner = self.cop0["planner"]
        code = set(self.cop0["code"])
        for stub, words in stubs:
            code.update(base + stub + 4 * index for index in range(len(words)))
        image = self.image

        def read(address):
            try:
                return image.word(address - base)
            except ValueError:
                return 0

        left = r5900cop0.remaining_hazards(read, code,
                                           self.cop0["runtime"], planner.view.dead,
                                           self.cop0["dead_ranges"])
        known = {site.address for site, _ in planner.left}
        for site, consumers in left:
            if site.address not in known:
                where = ", ".join(f"{address:08X}" for address, _ in consumers)
                self.note(site.address - base, f"COP0 check failed: {site.describe()} still open at {where}")
        self.cop0["open"] = len(left)

    def note(self, rva, message):
        self.notes.append(f"{self.path.name}: rva {rva:06X} {message}")
        self.counts["skipped"] += 1

    def cop0_details(self):
        """One line per COP0 site the plan fixed: where, what, how."""
        if not self.cop0:
            return []
        by_address = {}
        for name, address in self.symbols().items():
            # of two names for one address, the routine rather than an end label
            if address not in by_address or by_address[address].endswith("_End"):
                by_address[address] = name
        symbols = sorted(by_address.items())
        addresses = [address for address, _ in symbols]

        def where(address):
            index = bisect.bisect_right(addresses, address) - 1
            if index < 0:
                return f"{address:08X}"
            return f"{symbols[index][1]}+0x{address - symbols[index][0]:X}"

        how = {"nop": "NOP -> SYNC.P", "down": "shifted down into a NOP", "up": "shifted up into a NOP",
               "slot": "jump through a stub", "stub": "stub"}
        return [f"{self.path.name}: {where(address):36s} {what:28s} {how[method]}"
                for address, what, method in sorted(self.cop0["planner"].log)]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("paths", nargs="+", help="PE modules or folders with them")
    parser.add_argument("--out", help="write patched modules here instead of in place")
    parser.add_argument("--report", help="write the report to this file too")
    parser.add_argument("--dry-run", action="store_true", help="only count what would change")
    arguments = parser.parse_args()

    files = []
    for path in map(Path, arguments.paths):
        if path.is_dir():
            files += sorted(p for p in path.iterdir() if p.suffix.lower() in (".exe", ".dll", ".cpl", ".acm"))
        else:
            files.append(path)

    lines = [f"{'module':16s} {'in place':>8s} {'stub':>5s} {'stub+D':>6s} {'sync.p':>6s} "
             f"{'c0stub':>6s} {'skipped':>7s}  stubs in"]
    notes = []
    totals = {"A": 0, "B": 0, "C": 0, "sync": 0, "c0stub": 0, "skipped": 0}
    cop0_found = cop0_open = 0
    details = []
    for path in files:
        try:
            patch = Patch(path)
        except (ValueError, OSError, struct.error, KeyError):
            continue
        if patch.module.machine != 0x166:
            continue
        if not patch.run(arguments.dry_run):
            continue
        for key in totals:
            totals[key] += patch.counts[key]
        if patch.cop0:
            details += patch.cop0_details()
            cop0_found += patch.cop0["planner"].found
            cop0_open += patch.cop0.get("open", len(patch.cop0["planner"].left))
        notes += patch.notes
        lines.append(f"{path.name:16s} {patch.counts['A']:8d} {patch.counts['B']:5d} {patch.counts['C']:6d} "
                     f"{patch.counts['sync']:6d} {patch.counts['c0stub']:6d} "
                     f"{patch.counts['skipped']:7d}  {patch.placement}")
        if not arguments.dry_run:
            destination = Path(arguments.out) / path.name if arguments.out else path
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(bytes(patch.image.data))
    lines.append(f"\nloops rewritten: {totals['A']} in place, {totals['B']} with a stub, "
                 f"{totals['C']} with a stub carrying the delay slot; skipped {totals['skipped']}")
    lines.append(f"COP0 hazards: {cop0_found} found, {totals['sync']} SYNC.P in place, "
                 f"{totals['c0stub']} through a stub, {cop0_open} left open")
    if details:
        lines += ["", "COP0 sites (the write or TLB instruction, its kind, the fix):"] + details
    report = "\n".join(lines + ([""] + notes if notes else []))
    print(report)
    if arguments.report:
        Path(arguments.report).write_text(report + "\n", encoding="utf-8")
    return 1 if totals["skipped"] else 0


if __name__ == "__main__":
    sys.exit(main())
