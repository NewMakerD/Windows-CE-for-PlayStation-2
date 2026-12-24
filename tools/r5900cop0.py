#!/usr/bin/env python3
"""
r5900cop0.py - COP0 hazards of the R4000-class Windows CE kernel on the R5900.

The kernel (nk.exe) was written for MIPS cores that need a few NOPs after
MTC0 and the TLB instructions. The R5900 needs SYNC.P instead: the TX79
manual asks for one after every MTC0, and Linux on the PS2 puts one after
the TLB instructions as well. Following Linux, one SYNC.P between a write
and the first instruction that depends on it is enough, so a chain of
MTC0 may share one. The dependent instructions ("consumers") per site:

    MTC0 Status         what depends on it follows from the value written:
                        disable ($zero, AND/ANDI, XORI rt, rt, 1): loads,
                        stores, COP0 instructions, traps, leaving the
                        routine (JR, JAL, JALR) - a critical section begins;
                        leave the exception level (XORI rt, rt, 0x16):
                        the same, but loads/stores based on $zero (the
                        kernel data page, a global wired TLB entry) are fine;
                        enable (ORI rt, rt, 1): interrupts may come a little
                        late, only ERET and the TLB instructions count;
                        restore (any other value, before ERET or a return):
                        COP0 instructions and traps
    MTC0 EntryHi        loads/stores not based on $zero, COP0 instructions,
                        traps, leaving
    MTC0 Index, EntryLo0/1, PageMask, Wired, Context
                        TLB instructions, MFC0 of it, ERET, leaving
    MTC0 EPC, ErrorEPC, others
                        MFC0 of it, ERET, leaving
    TLBWI, TLBWR        loads/stores not based on $zero, TLBP/TLBR, ERET,
                        leaving
    TLBP, TLBR          MFC0 of Index (TLBR: EntryLo0/1, EntryHi,
                        PageMask), TLB instructions, ERET, leaving

MTC0 EntryHi directly followed by TLBWI/TLBWR needs nothing (TX79). WatchLo
and WatchHi ($18/$19) do not exist on the R5900 and are ignored. A consumer
more than WINDOW instructions away on every path is far enough.

A SYNC.P is put in, in this order of preference:
  nop     a NOP between the write and its first consumer becomes SYNC.P;
  down    the instructions after the write move down into the next NOP
          (no branch in between, nothing jumps into them), SYNC.P takes
          the place right after the write;
  up      the instructions from a NOP before the write up to it move up
          into that NOP, SYNC.P takes the place right after the write;
  slot    a write in the delay slot of a jump: the jump goes through a
          stub "sync.p; jump to the old target; nop";
  stub    the write (with the MTC0 right after it) and the next
          instruction (with its delay slot) move to a stub:
          "mtc0...; sync.p; X [; slot]; b back; nop"; the write's place
          becomes "b stub; nop".

Code the OAL patches at boot or the kernel copies elsewhere is listed by the
caller as frozen: it is neither changed nor moved. For the analysis the
caller can also give the words as the OAL leaves them at run time.
"""
import struct

import r5900scan

SYNC_P = 0x0000040F
NOP = 0x00000000
PLACEHOLDER_BRANCH = 0x1000FFFF          # b . (until the stub has its place)
WINDOW = 10

INDEX, RANDOM, ENTRYLO0, ENTRYLO1, CONTEXT, PAGEMASK, WIRED = 0, 1, 2, 3, 4, 5, 6
BADVADDR, COUNT, ENTRYHI, COMPARE, STATUS, CAUSE, EPC, PRID = 8, 9, 10, 11, 12, 13, 14, 15
ERROREPC = 30
TLB_REGISTERS = {INDEX, ENTRYLO0, ENTRYLO1, CONTEXT, PAGEMASK, WIRED}
IGNORED_REGISTERS = {18, 19}            # R4000 WatchLo/WatchHi
READ_ONLY_REGISTERS = {RANDOM, BADVADDR, PRID}

REGISTER_NAMES = {
    INDEX: "Index", RANDOM: "Random", ENTRYLO0: "EntryLo0", ENTRYLO1: "EntryLo1",
    CONTEXT: "Context", PAGEMASK: "PageMask", WIRED: "Wired", BADVADDR: "BadVAddr",
    COUNT: "Count", ENTRYHI: "EntryHi", COMPARE: "Compare", STATUS: "Status",
    CAUSE: "Cause", EPC: "EPC", PRID: "PRId", ERROREPC: "ErrorEPC",
}

TLB_OPS = {0x01: "tlbr", 0x02: "tlbwi", 0x06: "tlbwr", 0x08: "tlbp"}
TLB_NAMES = set(TLB_OPS.values())
MEMORY_OPCODES = {0x1A, 0x1B, 0x1E, 0x1F} | set(range(0x20, 0x30)) | \
    {0x31, 0x33, 0x35, 0x37, 0x39, 0x3D, 0x3F}


def cop0(word):
    """('mtc0'|'mfc0', rt, rd) or (name, None, None) for the other COP0
    instructions (tlbr, tlbwi, tlbwr, tlbp, eret, ei, di, cop0); else None."""
    if word >> 26 != 0x10:
        return None
    rs = (word >> 21) & 0x1F
    if rs in (0x00, 0x04):
        return ("mfc0" if rs == 0 else "mtc0"), (word >> 16) & 0x1F, (word >> 11) & 0x1F
    if rs == 0x10:
        name = {**TLB_OPS, 0x18: "eret", 0x38: "ei", 0x39: "di"}.get(word & 0x3F, "cop0")
        return name, None, None
    return "cop0", None, None


def memory_base(word):
    """Base register of a load/store/cache/pref, else None."""
    if word >> 26 in MEMORY_OPCODES:
        return (word >> 21) & 0x1F
    return None


def is_trap(word):
    return word >> 26 == 0 and (word & 0x3F) in (0x0C, 0x0D)       # syscall, break


def flow(word, address):
    """('next' | 'stop' | 'jump' | 'branch' | 'call', target): how execution
    leaves the instruction; the delay slot runs first except after ERET."""
    return r5900scan.control_flow(word, address)


def is_transfer(word):
    return flow(word, 0)[0] != "next"


def is_eret(word):
    return word == 0x42000018


def has_delay_slot(word):
    """A jump or branch (ERET has no delay slot)."""
    return is_transfer(word) and not is_eret(word)


class Site:
    """A COP0 write or TLB instruction whose effect needs a SYNC.P."""

    def __init__(self, address, word, kind, register=None, status_class=None):
        self.address = address
        self.word = word
        self.kind = kind                    # 'mtc0', 'tlbw', 'tlbp', 'tlbr'
        self.register = register
        self.status_class = status_class    # 'disable', 'exl', 'enable', 'restore'

    def describe(self):
        if self.kind == "mtc0":
            name = REGISTER_NAMES.get(self.register, f"${self.register}")
            return f"mtc0 {name}" + (f" ({self.status_class})" if self.status_class else "")
        return {"tlbw": "tlbwi/tlbwr", "tlbp": "tlbp", "tlbr": "tlbr"}[self.kind]

    def depends(self, word):
        """Does this instruction need the site's effect to be complete?"""
        op = cop0(word)
        name = op[0] if op else None
        if name == "mtc0":
            return False
        reads = op[2] if name == "mfc0" else None
        if self.kind == "mtc0" and self.register == STATUS:
            if self.status_class == "enable":
                return name == "eret" or name in TLB_NAMES
            if self.status_class == "restore":
                return name is not None or is_trap(word)
            if name is not None or is_trap(word):
                return True
            base = memory_base(word)
            if base is None:
                return False
            return self.status_class == "disable" or base != 0
        if self.kind == "mtc0" and self.register == ENTRYHI:
            if name is not None or is_trap(word):
                return True
            base = memory_base(word)
            return base is not None and base != 0
        if self.kind == "mtc0":
            if name == "mfc0":
                return reads == self.register
            if self.register in TLB_REGISTERS:
                return name == "eret" or name in TLB_NAMES
            return name == "eret"
        if self.kind == "tlbw":
            if name is not None:
                return name in ("eret", "tlbp", "tlbr")
            base = memory_base(word)
            return base is not None and base != 0
        # tlbp, tlbr
        if name == "mfc0":
            return reads == INDEX if self.kind == "tlbp" else reads in (ENTRYLO0, ENTRYLO1, ENTRYHI, PAGEMASK)
        return name == "eret" or name in TLB_NAMES

    def leaving_counts(self):
        """Does returning or calling out count as depending on it?"""
        return not (self.kind == "mtc0" and self.register == STATUS
                    and self.status_class in ("enable", "restore"))


class CodeView:
    """The words of a module's code as the plan changes them."""

    def __init__(self, read_word, code, targets, relocated, frozen, runtime=None):
        self.read_word = read_word          # address -> word in the module now
        self.code = set(code)               # addresses of code words
        self.targets = set(targets)         # addresses entered other than by falling through
        self.relocated = set(relocated)     # addresses a base relocation applies to
        self.frozen = set(frozen)           # addresses never to change or move
        self.runtime = dict(runtime or {})  # address -> word the OAL writes at boot
        self.edits = {}                     # address -> new word (in place)
        self.dead = set()                   # addresses no longer executed
        self.sync_at = set()                # stubs: reaching this address means a SYNC.P runs
        self.sync_after_slot = set()        # stubs: after this jump and its slot a SYNC.P runs

    def word(self, address):
        if address in self.edits:
            return self.edits[address]
        if address in self.runtime:
            return self.runtime[address]
        return self.read_word(address)

    def is_code(self, address):
        return address in self.code and address not in self.dead

    def in_delay_slot(self, address):
        return self.is_code(address - 4) and has_delay_slot(self.word(address - 4))

    def changeable(self, address):
        return self.is_code(address) and address not in self.frozen and address not in self.runtime


def status_class(view, address, rt):
    """What an MTC0 rt, Status at address does, judged by the instruction
    that computes rt right before it (before the jump whose delay slot it is
    in): 'disable', 'exl', 'enable' or 'restore'."""
    if rt == 0:
        return "disable"
    before = address - 4
    if view.in_delay_slot(address):
        before -= 4
    if not view.is_code(before):
        return "restore"
    word = view.word(before)
    opcode = word >> 26
    target = (word >> 16) & 0x1F
    if opcode == 0x00 and (word & 0x3F) == 0x24 and (word >> 11) & 0x1F == rt:
        return "disable"                                    # and rt, x, y
    if opcode == 0x0C and target == rt:
        return "disable"                                    # andi rt, x, mask
    if opcode == 0x0E and target == rt and (word >> 21) & 0x1F == rt:
        immediate = word & 0xFFFF
        if immediate == 0x0001:
            return "disable"                                # xori rt, rt, 1: IE off
        if immediate & 0x0002:
            return "exl"                                    # xori rt, rt, 0x16: EXL off
    if opcode == 0x0D and target == rt and (word >> 21) & 0x1F == rt and word & 0xFFFF == 0x0001:
        return "enable"                                     # ori rt, rt, 1: IE on
    return "restore"


def find_sites(view, dead_ranges=()):
    sites = []
    for address in sorted(view.code):
        if not view.is_code(address) or any(low <= address < high for low, high in dead_ranges):
            continue
        word = view.word(address)
        op = cop0(word)
        if op is None:
            continue
        name, rt, rd = op
        if name == "mtc0":
            if rd in IGNORED_REGISTERS or rd in READ_ONLY_REGISTERS:
                continue
            following = cop0(view.word(address + 4))
            if rd == ENTRYHI and following and following[0] in ("tlbwi", "tlbwr") \
                    and not view.in_delay_slot(address):
                continue
            kind_of_status = status_class(view, address, rt) if rd == STATUS else None
            sites.append(Site(address, word, "mtc0", rd, kind_of_status))
        elif name in ("tlbwi", "tlbwr"):
            sites.append(Site(address, word, "tlbw"))
        elif name in ("tlbp", "tlbr"):
            sites.append(Site(address, word, name))
    return sites


def successors_after(view, address):
    """Where execution goes after the transfer at address and its delay slot:
    ([addresses], leaves) - leaves when it returns or calls out."""
    word = view.word(address)
    kind, target = flow(word, address)
    if kind in ("stop", "call") or target is None:
        return [], True
    if kind == "branch":
        return [target, address + 8], False
    return [target], False


def hazards(view, site):
    """[(address, reason)] of what depends on the site within WINDOW
    instructions on some path before a SYNC.P; empty when nothing does."""
    found = []
    if view.in_delay_slot(site.address):
        jump = site.address - 4
        if jump in view.sync_after_slot:
            return []
        starts, leaves = successors_after(view, jump)
        if leaves:
            return [(jump, "leaves")] if site.leaving_counts() else []
        states = [(start, 1) for start in starts]
    else:
        states = [(site.address + 4, 0)]
    visited = set()
    while states:
        address, count = states.pop()
        while count < WINDOW and (address, count) not in visited:
            visited.add((address, count))
            if address in view.sync_at:
                break
            if not view.is_code(address):
                found.append((address, "leaves code"))
                break
            word = view.word(address)
            if word == SYNC_P:
                break
            if site.depends(word):
                found.append((address, "depends"))
                break
            count += 1
            if is_eret(word):
                break                       # (when the site matters to ERET, depends() said so)
            if not is_transfer(word):
                address += 4
                continue
            slot = view.word(address + 4)
            if slot == SYNC_P:
                break
            if site.depends(slot):
                found.append((address + 4, "depends"))
                break
            count += 1
            if address in view.sync_after_slot:
                break
            following, leaves = successors_after(view, address)
            if leaves:
                if site.leaving_counts():
                    found.append((address, "leaves"))
                break
            for extra in following[1:]:
                states.append((extra, count))
            address = following[0]
    return found


def straight_run(view, start, limit=WINDOW):
    """Addresses from start on, up to and with the delay slot of the first
    transfer (all paths pass through them), at most limit of them."""
    run = []
    address = start
    while len(run) < limit and view.is_code(address):
        run.append(address)
        word = view.word(address)
        if is_transfer(word):
            if has_delay_slot(word) and view.is_code(address + 4):
                run.append(address + 4)
            break
        address += 4
    return run


def chain_end(view, site):
    """Last address of the run of MTC0 that starts at the site."""
    address = site.address
    if site.kind != "mtc0":
        return address
    while view.changeable(address + 4):
        op = cop0(view.word(address + 4))
        if not op or op[0] != "mtc0":
            break
        address += 4
    return address


def short_loop_slot(view, address):
    """Is address the delay slot of a backward branch closing a loop of at
    most seven instructions (the R5900 short-loop erratum wants a NOP there)?"""
    branch_address = address - 4
    if not view.is_code(branch_address):
        return False
    found = r5900scan.branch(view.word(branch_address), branch_address)
    if not found:
        return False
    target, conditional = found
    return conditional and target <= branch_address and (branch_address - target) // 4 + 2 <= 7


def links(word):
    """BLTZAL/BGEZAL(L): branches that also write $ra."""
    return word >> 26 == 0x01 and (word >> 16) & 0x1F in (0x10, 0x11, 0x12, 0x13)


class Stub:
    """Code put after the module's code; built once its address is known.

    kind 'slot': the jump at `address` (with the write in its delay slot)
    goes to "sync.p; <jump to the old target>; nop".
    kind 'stub': `address` becomes "b stub; nop"; the stub carries the
    instructions `words` from the addresses `moved` (the first `chain` of
    them MTC0), a SYNC.P after the chain, and goes back to `back`."""

    def __init__(self, kind, address, moved=(), words=(), back=None, chain=0,
                 jump_word=None, jump_target=None, relocated=False):
        self.kind = kind
        self.address = address
        self.moved = list(moved)
        self.words = list(words)
        self.back = back
        self.chain = chain
        self.jump_word = jump_word
        self.jump_target = jump_target
        self.relocated = relocated

    def size(self):
        """Words the stub may need (an upper bound)."""
        if self.kind == "slot":
            return 3
        rest = self.words[self.chain:]
        size = self.chain + 1 + len(rest) + 2
        if rest and r5900scan.branch(rest[0], 0) and r5900scan.branch(rest[0], 0)[1]:
            size += 2                       # a conditional branch out of reach: j target; nop
        return size


class Planner:
    """Finds the hazards of a module's code and plans the SYNC.P for them."""

    def __init__(self, view, dead_ranges=()):
        self.view = view
        self.dead_ranges = list(dead_ranges)
        self.counts = {"nop": 0, "down": 0, "up": 0, "slot": 0, "stub": 0}
        self.stubs = []
        self.log = []                       # (address, site, method)
        self.left = []                      # (site, consumers) nothing could fix
        self.found = 0

    def sites(self):
        return find_sites(self.view, self.dead_ranges)

    def open_hazards(self):
        result = []
        for site in self.sites():
            consumers = hazards(self.view, site)
            if consumers:
                result.append((site, consumers))
        return result

    def run(self, limit=1000):
        """Fix the open hazards one by one, the last in the code first (a
        SYNC.P for a later write often covers the earlier ones as well),
        analysing again after every change."""
        self.found = len(self.open_hazards())
        given_up = set()
        for _ in range(limit):
            pending = [(site, consumers) for site, consumers in self.open_hazards()
                       if site.address not in given_up]
            if not pending:
                break
            site, consumers = pending[-1]
            for method in (self.try_nop, self.try_down, self.try_up, self.try_slot, self.try_stub):
                if method(site):
                    name = method.__name__[4:]
                    self.counts[name] += 1
                    self.log.append((site.address, site.describe(), name))
                    break
            else:
                given_up.add(site.address)
                self.left.append((site, consumers))
        return self

    # -- in place -----------------------------------------------------------
    def try_nop(self, site):
        """A NOP after the site, before anything that depends on it, becomes
        SYNC.P (preferably one outside a delay slot)."""
        view = self.view
        if view.in_delay_slot(site.address):
            return False
        choice = None
        for address in straight_run(view, site.address + 4):
            word = view.word(address)
            if site.depends(word):
                break
            if word == NOP and view.changeable(address) and not short_loop_slot(view, address):
                if not view.in_delay_slot(address):
                    choice = address
                    break
                if choice is None:
                    choice = address
        if choice is None:
            return False
        view.edits[choice] = SYNC_P
        return True

    def try_down(self, site):
        """Move the instructions after the site (after its MTC0 chain) down
        into the next NOP; SYNC.P goes right after the chain. The moved
        instructions may end with an ERET, which has no delay slot."""
        view = self.view
        if view.in_delay_slot(site.address):
            return False
        end = chain_end(view, site)
        block = []
        address = end + 4
        while len(block) < WINDOW and view.is_code(address):
            word = view.word(address)
            if word == NOP and block:
                changed = block + [address]
                if not self.can_change(changed) or \
                        any(a in view.targets for a in changed[1:]):
                    return False
                words = [view.word(a) for a in block]
                view.edits[end + 4] = SYNC_P
                for offset, value in enumerate(words):
                    view.edits[end + 8 + 4 * offset] = value
                return True
            if is_transfer(word) and not (is_eret(word) and view.word(address + 4) == NOP):
                return False
            block.append(address)
            address += 4
        return False

    def try_up(self, site):
        """Move the instructions from the NOP before the site up to the end of
        its chain up by one word; SYNC.P takes the last place."""
        view = self.view
        if view.in_delay_slot(site.address):
            return False
        end = chain_end(view, site)
        address = site.address - 4
        while view.is_code(address) and site.address - address <= 4 * WINDOW:
            word = view.word(address)
            if is_transfer(word) or view.in_delay_slot(address):
                return False
            if word == NOP:
                before = view.word(address - 4) if view.is_code(address - 4) else None
                if before is None or has_delay_slot(before):
                    return False
                before_op = cop0(before)
                if before_op and before_op[0] == "mfc0":
                    return False                    # keep the padding after an MFC0
                changed = list(range(address, end + 4, 4))
                if not self.can_change(changed) or \
                        any(a in view.targets for a in changed[1:]):
                    return False
                words = [view.word(a) for a in changed[1:]]
                for offset, value in enumerate(words):
                    view.edits[address + 4 * offset] = value
                view.edits[end] = SYNC_P
                return True
            address -= 4
        return False

    def can_change(self, addresses):
        view = self.view
        return all(view.changeable(a) and a not in view.relocated for a in addresses)

    # -- stubs --------------------------------------------------------------
    def try_slot(self, site):
        """A write in the delay slot of an unconditional jump or a JR: the jump
        goes through "sync.p; jump; nop"."""
        view = self.view
        if not view.in_delay_slot(site.address):
            return False
        jump = site.address - 4
        word = view.word(jump)
        kind, target = flow(word, jump)
        if not view.changeable(jump) or links(word):
            return False
        is_jr = word >> 26 == 0 and word & 0x3F == 0x08
        if not (kind == "jump" or is_jr):
            return False
        relocated = jump in view.relocated
        if relocated and word >> 26 != 0x02:
            return False                            # only a J may carry a relocation
        self.stubs.append(Stub("slot", jump, jump_word=word, jump_target=target,
                               relocated=relocated))
        view.sync_after_slot.add(jump)              # the jump word changes when the stub is built
        view.frozen.update((jump, site.address))
        if target is not None:
            view.targets.add(target)
        return True

    def try_stub(self, site):
        """The site's MTC0 chain (and, for a single write, the next instruction
        with its delay slot) moves to "mtc0...; sync.p; X; b back; nop"."""
        view = self.view
        if view.in_delay_slot(site.address):
            return False
        end = chain_end(view, site)
        moved = list(range(site.address, end + 4, 4))
        chain = len(moved)
        if chain == 1:
            following = site.address + 4
            if not view.is_code(following):
                return False
            word = view.word(following)
            moved.append(following)
            if is_transfer(word):
                if links(word):
                    return False
                if has_delay_slot(word):
                    moved.append(following + 4)
        back = moved[-1] + 4
        if not self.can_change(moved) or any(a in view.targets for a in moved[1:]):
            return False
        words = [view.word(a) for a in moved]
        self.stubs.append(Stub("stub", site.address, moved, words, back, chain))
        view.edits[site.address] = PLACEHOLDER_BRANCH      # "b stub", built later
        view.edits[site.address + 4] = NOP
        view.sync_at.add(site.address)
        view.dead.update(moved[2:])
        view.frozen.update(moved)
        view.targets.add(back)                      # the stub comes back there
        return True


def encode_branch(word, source, target):
    """Branch word (opcode and registers from word) from source to target, or None."""
    offset = (target - (source + 4)) // 4
    if not -0x8000 <= offset <= 0x7FFF:
        return None
    return (word & 0xFFFF0000) | (offset & 0xFFFF)


def encode_j(opcode, source, target):
    if (source + 4) & 0xF0000000 != target & 0xF0000000:
        raise ValueError(f"J from {source:#x} cannot reach {target:#x}")
    return (opcode << 26) | ((target >> 2) & 0x03FFFFFF)


def build_stub(stub, at):
    """(words, relocations [(5, address)], edits {address: word}) for the stub
    placed at address at (relocation type 5 = MIPS_JMPADDR, for each J)."""
    words = []
    relocations = []
    edits = {}

    def transfer(source, target):
        word = encode_branch(0x10000000, source, target)            # beq $0, $0
        if word is None:
            word = encode_j(0x02, source, target)
            relocations.append((5, source))
        return word

    if stub.kind == "slot":
        words.append(SYNC_P)
        word = stub.jump_word
        if word >> 26 == 0 and word & 0x3F == 0x08:                 # jr rs
            words += [word, NOP]
        else:
            words += [transfer(at + 4, stub.jump_target), NOP]
        if stub.relocated:
            edits[stub.address] = encode_j(0x02, stub.address, at)  # its JMPADDR stays
        else:
            edits[stub.address] = transfer(stub.address, at)
        return words, relocations, edits

    words += stub.words[:stub.chain]
    words.append(SYNC_P)
    far = None
    branch_index = None
    rest = stub.words[stub.chain:]
    if rest:
        first = rest[0]
        original = stub.moved[stub.chain]
        source = at + 4 * len(words)
        found = r5900scan.branch(first, original)
        if found:
            target, conditional = found
            if conditional:
                moved = encode_branch(first, source, target)
                if moved is None:
                    far = target
                    branch_index = len(words)
                    moved = first
                words.append(moved)
            else:
                words.append(transfer(source, target))
        elif first >> 26 in (0x02, 0x03):
            raise ValueError("a J/JAL carries a relocation and is not moved")
        else:
            words.append(first)
        words += rest[1:]
    words += [transfer(at + 4 * len(words), stub.back), NOP]
    if far is not None:
        far_at = at + 4 * len(words)
        words[branch_index] = encode_branch(words[branch_index], at + 4 * branch_index, far_at)
        words += [transfer(far_at, far), NOP]
    edits[stub.address] = transfer(stub.address, at)
    edits[stub.address + 4] = NOP
    return words, relocations, edits


def entry_points(module, code):
    """Addresses execution may enter other than by falling through: branch
    and jump targets, return addresses after calls, code addresses the
    module takes (HIGHLOW pointers, HIGHADJ pairs), .pdata functions,
    exports and the entry point. module is an r5900scan.PeModule, code the
    set of code addresses."""
    base = module.image_base
    text_rva, text_size = module.sections[".text"][:2]
    low, high = base + text_rva, base + text_rva + text_size
    code_bytes = module.section_bytes(".text")
    result = set()
    for address in code:
        offset = address - low
        if not 0 <= offset <= len(code_bytes) - 4:
            continue
        word = struct.unpack_from("<I", code_bytes, offset)[0]
        kind, target = flow(word, address)
        if target is not None:
            result.add(target)
        if kind == "call":
            result.add(address + 8)
    for kind, rva, extra in module.relocations():
        offset = module.rva_to_offset(rva)
        if offset is None or offset + 4 > len(module.data):
            continue
        if kind == 3:
            pointer = struct.unpack_from("<I", module.data, offset)[0]
        elif kind == 4 and extra is not None:
            high_half = struct.unpack_from("<I", module.data, offset)[0] & 0xFFFF
            low_half = extra - 0x10000 if extra & 0x8000 else extra
            pointer = ((high_half << 16) + low_half) & 0xFFFFFFFF
        else:
            continue
        if low <= pointer < high:
            result.add(pointer)
    if ".pdata" in module.sections:
        pdata = module.section_bytes(".pdata")
        for offset in range(0, len(pdata) - r5900scan.PDATA_ENTRY_SIZE + 1, r5900scan.PDATA_ENTRY_SIZE):
            begin = struct.unpack_from("<I", pdata, offset)[0]
            if begin:
                result.add(begin)
    result.update(base + rva for rva in module.exports())
    if module.entry_rva:
        result.add(base + module.entry_rva)
    return result


def remaining_hazards(read_word, code, runtime=None, dead=(), dead_ranges=()):
    """[(site, consumers)] still open in finished code (stubs included in code)."""
    view = CodeView(read_word, code, (), (), (), runtime)
    view.dead.update(dead)
    return [(site, found) for site in find_sites(view, dead_ranges)
            for found in [hazards(view, site)] if found]
