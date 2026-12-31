# make_iop.py --modules <folder with the disc's MODULES files> --out <folder>
#
# Translates the game's sound modules (IOP, MIPS R3000) from the disc files to C++ (iop_programs.cpp) for
# src/ps2xIOP/src/emulator/iop_aot.h. The output holds translated game code: it stays on the PC of the person
# who built it (out/ is ignored by git).
#
# 1. The eight modules are loaded into a 2 MB picture of IOP memory the way IopModuleLoader::load does it: one
#    after the other from 0x10000, each at the next multiple of 256, relocations applied. The addresses only
#    depend on the order of loading and the sizes, so they are the same in every run of the game.
# 2. Functions and entry points come from the modules alone: module entry, call targets, code addresses in
#    relocated data (jump tables, function pointers, export tables) and code after a return; then everything
#    reached from there.
# 3. One C++ function per stretch of code, one block per entry point (branch and call targets, return points,
#    addresses after a function's end, and the instructions after 16-bit loads and stores, where execution
#    comes back after a sound register access). A block is the straight line from its entry to the next branch
#    with its delay slot. Blocks from different entries overlap rather than end at each other. A block checks
#    that its instructions are still in IOP RAM and that all of them fit in the budget, keeps registers in C++
#    locals and writes the changed ones back at every exit. Anything the interpreter's runPlain refuses (an
#    address outside RAM, an overflow, an import stub, a system instruction) leaves the block before that
#    instruction, in the interpreter's state, with "step" as the reason.
#
# So a different module or address in the running game is safe: the check fails and the interpreter runs.
import argparse
import bisect
import os
import struct
import sys

RAM_SIZE = 2 << 20
LOAD_BASE = 0x10000  # kModuleLoadBase in iop_emulator_const.h
LOAD_ORDER = ('SIO2MAN', 'MCMAN', 'MCSERV', 'PADMAN', 'IOPUTY', 'FIO', 'LIBSD', 'SDRV_IOP')  # as the game loads them
TRANSLATE = ('FIO', 'LIBSD', 'SDRV_IOP')
# Offsets in SDRV_IOP where scanSkip and voiceSkip (iop_emulator.cpp) act: a block ends before them and none
# starts there. The emulator names them by address, which is why the module has to lie at SDRV_BASE.
SDRV_BASE = 0x80400
SDRV_HOOKS = (0x1480, 0x14F8, 0x1570, 0x15B8, 0x1600, 0x1694, 0x2A4C, 0x2B14, 0xA224, 0xA5B8, 0xC708)
# fioPollCheck (iop_emulator.cpp) replaces the 100 us of this wait in FIO by PS2X_IOP_FIO_POLL_US (1000).
FIO_POLL_OFFSET, FIO_POLL_FROM, FIO_POLL_TO = 0x490, 100, 1000
MAXLEN = 48


class Error(Exception):
    pass


# --- the modules in IOP memory
ram = bytearray(RAM_SIZE)
RANGES = []  # [start, end) of the code to translate
HOOKS = set()
word = lambda p: int.from_bytes(ram[p:p + 4], 'little')
inr = lambda p: any(a <= p < b for a, b in RANGES)
s16 = lambda v: v - 0x10000 if v & 0x8000 else v


def setword(p, v):
    ram[p:p + 4] = (v & 0xFFFFFFFF).to_bytes(4, 'little')


class Module:
    """One IRX file at its place in IOP memory. pointers: relocated places that hold an address of the module."""

    def __init__(self, path, cursor):
        self.name = os.path.basename(path)
        try:
            with open(path, 'rb') as f:
                d = f.read()
        except OSError as e:
            raise Error(f'cannot read {path}: {e.strerror}')
        try:
            self.load(d, cursor)
        except (struct.error, IndexError):
            raise Error(f'{path} is damaged (not a complete IRX file)')

    def load(self, d, cursor):
        if d[:4] != b'\x7fELF' or struct.unpack_from('<HH', d, 16) != (0xFF80, 8):
            raise Error(f'{self.name} is not a relocatable IOP module')
        entry, phoff, shoff = struct.unpack_from('<III', d, 24)
        phsize, phnum, shsize, shnum = struct.unpack_from('<HHHH', d, 42)
        programs = [struct.unpack_from('<8I', d, phoff + i * phsize) for i in range(phnum)]
        sections = [struct.unpack_from('<10I', d, shoff + i * shsize) for i in range(shnum)]
        loads = [p for p in programs if p[0] == 1 and p[5]]
        if not loads or min(p[2] for p in loads) != 0:
            raise Error(f'{self.name}: unexpected layout')
        self.base = base = (cursor + 0xFF) & ~0xFF
        self.end = base + ((max(p[2] + p[5] for p in loads) + 0xFF) & ~0xFF)
        if self.end > RAM_SIZE:
            raise Error(f'{self.name} does not fit in IOP memory')
        for _, offset, vaddr, _, filesz, _, _, _ in loads:
            if offset + filesz > len(d):
                raise Error(f'{self.name} is cut off')
            ram[base + vaddr:base + vaddr + filesz] = d[offset:offset + filesz]
        self.entry = base + entry
        for p in programs:
            if p[0] == 0x70000080:
                self.entry = base + struct.unpack_from('<I', d, p[1] + 4)[0]
        code = [s for s in sections if s[1] == 1 and s[2] & 6 == 6]  # allocated and executable
        if len(code) != 1:
            raise Error(f'{self.name}: {len(code)} code sections, 1 expected')
        self.text = (base + code[0][3], base + code[0][3] + code[0][5])
        self.pointers = {}
        for s in sections:
            if s[1] == 9:
                self.relocate(d, s)
            elif s[1] == 4:
                raise Error(f'{self.name}: RELA relocations are not supported')

    def relocate(self, d, section):
        base = self.base
        high = []  # HI16 places waiting for their LO16
        for o in range(section[4], section[4] + section[5], 8):
            offset, info = struct.unpack_from('<II', d, o)
            p = base + offset
            kind_ = info & 0xFF
            if info >> 8 or p + 4 > self.end:
                raise Error(f'{self.name}: unexpected relocation')
            w = word(p)
            if kind_ == 2:
                setword(p, w + base)
                self.pointers[p] = word(p)
            elif kind_ == 4:
                setword(p, (w & 0xFC000000) | ((((w & 0x3FFFFFF) << 2) + base) >> 2 & 0x3FFFFFF))
            elif kind_ == 5:
                high.append(p)
            elif kind_ == 6:
                for h in high:
                    full = (s16(word(h) & 0xFFFF) << 16) + s16(w & 0xFFFF) + base
                    setword(h, (word(h) & 0xFFFF0000) | ((full + 0x8000) >> 16 & 0xFFFF))
                    self.pointers[h] = full & 0xFFFFFFFF
                high = []
                setword(p, (w & 0xFFFF0000) | (w + base & 0xFFFF))
            elif kind_ != 0:
                raise Error(f'{self.name}: relocation type {kind_} is not supported')


# --- instructions
F = lambda w: (w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63, w & 0xFFFF)
ALU3 = {0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1A, 0x1B, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2A, 0x2B}
MEM = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x28, 0x29, 0x2A, 0x2B, 0x2E}


def kind(p):
    """'br' (has a delay slot), 'ok' or 'no' (the interpreter's runPlain would refuse or stop there)."""
    w = word(p); op, rs, rt, rd, sa, fn, imm = F(w)
    if op == 0:
        if fn in (8, 9):
            if w == 0x03E00008 and (word(p + 4) & 0xFFFF0000) == 0x24000000:
                return 'no'  # import stub
            return 'br'
        return 'ok' if fn in ALU3 else 'no'
    if op == 1:
        return 'br' if rt in (0, 1, 0x10, 0x11) else 'no'
    if op in (2, 3, 4, 5, 6, 7):
        return 'br'
    return 'ok' if 8 <= op <= 15 or op in MEM else 'no'


def target(p):
    w = word(p); op, rs, rt, rd, sa, fn, imm = F(w)
    if op in (2, 3): return ((p + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2)
    if op in (1, 4, 5, 6, 7): return (p + 4 + (s16(imm) << 2)) & 0xFFFFFFFF
    return None


def block(p0):
    """Instruction addresses of the block and how it ends: 'br' or 'fall'."""
    out = []; p = p0
    while inr(p) and len(out) < MAXLEN:
        if p in HOOKS and p != p0: return out, 'fall'
        k = kind(p)
        if k == 'no': return out, 'fall'
        if k == 'br':
            if not inr(p + 4) or kind(p + 4) != 'ok' or (p + 4) in HOOKS: return out, 'fall'
            return out + [p, p + 4], 'br'
        out.append(p); p += 4
    return out, 'fall'


# --- entry points
def find_entries(modules):
    """(entry points, function starts) of the code in RANGES."""
    seeds = set()
    starts = set()
    called = set()
    for m in modules:
        a, b = m.text
        seeds.add(m.entry)
        seeds.update(t for t in m.pointers.values() if t & 3 == 0)
        for p in range(a, b, 4):
            if word(p) == 0x03E00008:  # code after a return
                q = p + 8
                while q < b and word(q) == 0:
                    q += 4
                if q < b and block(q)[0]:
                    seeds.add(q)
                    starts.add(q)
            if kind(p) == 'br' and F(word(p))[0] == 3:
                seeds.add(target(p))
                starts.add(target(p))
                called.add(target(p))
    # A return in the middle of a function is not its end: no start where a branch leads across it.
    crossed = set()
    order = sorted(starts - called)
    for m in modules:
        for p in range(*m.text, 4):
            if kind(p) == 'br' and F(word(p))[0] in (1, 2, 4, 5, 6, 7):
                lo, hi = sorted((p, target(p)))
                if hi - lo < 0x4000:
                    crossed.update(order[bisect.bisect_right(order, lo):bisect.bisect_right(order, hi)])
    starts -= crossed
    entries = set()
    todo = [s for s in seeds if inr(s)]
    while todo:
        p = todo.pop()
        if p in entries or not inr(p):
            continue
        if p in HOOKS:
            todo.append(p + 4)
            continue
        ins, end = block(p)
        if not ins:
            continue
        entries.add(p)
        last = ins[-1]
        if end == 'br':
            t = target(ins[-2])
            if t is not None:
                todo.append(t)
            todo.append(last + 4)
        else:
            todo += [last + 4, last + 8]
        for q in ins:
            if F(word(q))[0] in (0x21, 0x25, 0x29):
                todo += [q + 4, q + 8]
    return sorted(entries), sorted(s for s in starts if inr(s))


group_of = {}  # entry point -> number of its C++ function


def emit(e, mine):
    ins, end = block(e); k = len(ins); o = []
    w = o.append
    w(f'L{e:X}:')
    w('    {')
    cond = []; i = 0
    while i < k:
        if i + 1 < k: cond.append(f'(LD64(c.ram + 0x{ins[i]:X}u) ^ 0x{word(ins[i]) | (word(ins[i + 1]) << 32):X}ull)'); i += 2
        else: cond.append(f'(LD32(c.ram + 0x{ins[i]:X}u) ^ 0x{word(ins[i]):X}u)'); i += 1
    w(f'    if (c.n + {k}u > c.limit || ({" | ".join(cond)}) != 0u) {{ c.cpu->pc = 0x{e:X}u; c.st = 2u; return; }}')
    cur = {}; dirty = {}; pend = None; lastload = None; hl = {'hi': None, 'lo': None}; hldirty = set()

    def R(x):
        if x == 0: return '0u'
        if x not in cur:
            cur[x] = f'r{x}'; w(f'    const uint32_t r{x} = c.g[{x}];')
        return cur[x]

    def spill():
        return ''.join(f'c.g[{x}] = {v}; ' for x, v in sorted(dirty.items())) + ''.join(f'c.cpu->{h} = {hl[h]}; ' for h in sorted(hldirty))

    def loadstate():
        s = ''
        if lastload: s += f'c.cpu->pendingLoadReg = {lastload[0]}u; c.cpu->pendingLoadValue = {lastload[1]}; '
        return s

    br = None
    for i, p in enumerate(ins):
        W = word(p); op, rs, rt, rd, sa, fn, imm = F(W); sm = s16(imm) & 0xFFFFFFFF
        written = 0; newload = None

        def setreg(x, expr):
            nonlocal written
            if x == 0: return
            w(f'    const uint32_t t{i} = {expr};'); cur[x] = f't{i}'; dirty[x] = f't{i}'; written = x

        def refuse(cond_):
            s = spill() + loadstate()
            if pend: s += 'c.cpu->pendingLoad = true; '
            if br is not None: s += f'c.cpu->branchPending = {br[0]}; c.cpu->branchTarget = {br[0]} ? {br[1]} : 0u; '
            elif i: s += 'c.cpu->branchTarget = 0u; '
            w(f'    if ({cond_}) {{ {s}c.cpu->pc = 0x{p:X}u; c.n += {i}u; c.st = 1u; return; }}')

        if W == 0: pass
        elif op == 0:
            if fn in (0, 2, 3):
                setreg(rd, {0: f'{R(rt)} << {sa}', 2: f'{R(rt)} >> {sa}', 3: f'static_cast<uint32_t>(static_cast<int32_t>({R(rt)}) >> {sa})'}[fn])
            elif fn in (4, 6, 7):
                a, b = R(rt), R(rs)
                setreg(rd, {4: f'{a} << ({b} & 31u)', 6: f'{a} >> ({b} & 31u)', 7: f'static_cast<uint32_t>(static_cast<int32_t>({a}) >> ({b} & 31u))'}[fn])
            elif fn in (0x10, 0x12):
                h = 'hi' if fn == 0x10 else 'lo'
                if rd: setreg(rd, hl[h] or f'c.cpu->{h}')
            elif fn in (0x11, 0x13):
                h = 'hi' if fn == 0x11 else 'lo'; w(f'    const uint32_t {h}{i} = {R(rs)};'); hl[h] = f'{h}{i}'; hldirty.add(h)
            elif fn in (0x18, 0x19, 0x1A, 0x1B):
                w(f'    uint32_t hi{i}, lo{i}; {({0x18: "MULT", 0x19: "MULTU", 0x1A: "DIV", 0x1B: "DIVU"})[fn]}({R(rs)}, {R(rt)}, hi{i}, lo{i});') if (R(rs), R(rt)) else None
                hl['hi'] = f'hi{i}'; hl['lo'] = f'lo{i}'; hldirty |= {'hi', 'lo'}
            elif fn in (0x20, 0x22):
                a, b = R(rs), R(rt); w(f'    const int64_t x{i} = static_cast<int64_t>(static_cast<int32_t>({a})) {"+" if fn == 0x20 else "-"} static_cast<int32_t>({b});')
                refuse(f'x{i} > INT32_MAX || x{i} < INT32_MIN'); setreg(rd, f'static_cast<uint32_t>(static_cast<int32_t>(x{i}))')
            elif fn == 8:
                t = R(rs); w(f'    const uint32_t bt{i} = {t};'); br = ('true', f'bt{i}')
            elif fn == 9:
                # the interpreter writes the link first, then reads rs
                setreg(rd or 31, f'0x{p + 8:X}u'); t = R(rs); w(f'    const uint32_t bt{i} = {t};'); br = ('true', f'bt{i}')
            else:
                a, b = R(rs), R(rt)
                setreg(rd, {0x21: f'{a} + {b}', 0x23: f'{a} - {b}', 0x24: f'{a} & {b}', 0x25: f'{a} | {b}', 0x26: f'{a} ^ {b}', 0x27: f'~({a} | {b})',
                            0x2A: f'static_cast<int32_t>({a}) < static_cast<int32_t>({b}) ? 1u : 0u', 0x2B: f'{a} < {b} ? 1u : 0u'}[fn])
        elif op == 1:
            if rt & 0x10: setreg(31, f'0x{p + 8:X}u')
            a = R(rs); w(f'    const bool tk{i} = static_cast<int32_t>({a}) {">=" if rt & 1 else "<"} 0;'); br = (f'tk{i}', f'0x{target(p):X}u')
        elif op in (2, 3):
            if op == 3: setreg(31, f'0x{p + 8:X}u')
            br = ('true', f'0x{target(p):X}u')
        elif op in (4, 5):
            a, b = R(rs), R(rt)
            if rs == rt: br = ('true' if op == 4 else 'false', f'0x{target(p):X}u')
            else: w(f'    const bool tk{i} = {a} {"==" if op == 4 else "!="} {b};'); br = (f'tk{i}', f'0x{target(p):X}u')
        elif op in (6, 7):
            a = R(rs); w(f'    const bool tk{i} = static_cast<int32_t>({a}) {"<=" if op == 6 else ">"} 0;'); br = (f'tk{i}', f'0x{target(p):X}u')
        elif op == 8:
            a = R(rs); w(f'    const int64_t x{i} = static_cast<int64_t>(static_cast<int32_t>({a})) + ({s16(imm)});')
            refuse(f'x{i} > INT32_MAX || x{i} < INT32_MIN'); setreg(rt, f'static_cast<uint32_t>(static_cast<int32_t>(x{i}))')
        elif op == 9: setreg(rt, f'{R(rs)} + 0x{sm:X}u')
        elif op == 10: setreg(rt, f'static_cast<int32_t>({R(rs)}) < ({s16(imm)}) ? 1u : 0u')
        elif op == 11: setreg(rt, f'{R(rs)} < 0x{sm:X}u ? 1u : 0u')
        elif op == 12: setreg(rt, f'{R(rs)} & 0x{imm:X}u')
        elif op == 13: setreg(rt, f'{R(rs)} | 0x{imm:X}u')
        elif op == 14: setreg(rt, f'{R(rs)} ^ 0x{imm:X}u')
        elif op == 15: setreg(rt, f'0x{imm << 16:X}u')
        else:
            a = R(rs); v = R(rt) if op >= 0x28 or op in (0x22, 0x26) else None
            w(f'    const uint32_t a{i} = {a} + 0x{sm:X}u; const uint32_t p{i} = a{i} & 0x1FFFFFFFu;')
            if op in (0x20, 0x24, 0x28): refuse(f'p{i} >= 0x200000u')
            elif op in (0x21, 0x25, 0x29): refuse(f'(a{i} & 1u) != 0u || p{i} + 1u >= 0x200000u')
            elif op in (0x23, 0x2B): refuse(f'(a{i} & 3u) != 0u || p{i} + 3u >= 0x200000u')
            else: refuse(f'(p{i} & ~3u) + 3u >= 0x200000u')
            if op < 0x28:
                ex = {0x20: f'static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(c.ram[p{i}])))', 0x24: f'c.ram[p{i}]',
                      0x21: f'static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(LD16(c.ram + p{i}))))', 0x25: f'LD16(c.ram + p{i})',
                      0x23: f'LD32(c.ram + p{i})', 0x22: f'LWL({v}, LD32(c.ram + (p{i} & ~3u)), a{i})', 0x26: f'LWR({v}, LD32(c.ram + (p{i} & ~3u)), a{i})'}[op]
                if rt: w(f'    const uint32_t d{i} = {ex};'); newload = (rt, f'd{i}')
            else:
                w(f'    {({0x28: "ST8", 0x29: "ST16", 0x2B: "ST32", 0x2A: "SWL", 0x2E: "SWR"})[op]}<Log>(c, p{i}, {v}' + (f', a{i}' if op in (0x2A, 0x2E) else '') + ');')
        # the load delay: the previous instruction's load lands now unless this one wrote that register
        if pend and pend[0] != written:
            cur[pend[0]] = pend[1]; dirty[pend[0]] = pend[1]
        pend = newload
        if newload: lastload = newload
    s = spill() + loadstate()
    w(f'    {s}c.n += {k}u;')
    if pend: w('    c.cpu->pendingLoad = true;')

    def go(t):
        return f'goto L{t:X};' if t in mine and not pend else f'{{ c.cpu->pc = 0x{t:X}u; return; }}'

    def call(t, ret):
        # A guest call is a C++ call: when the callee is back at the return address, go on here. Any
        # other way out of it (budget used up, step needed) leaves through the dispatcher. The C++ stack
        # is as deep as the guest's calls (a guest return is a C++ return).
        if pend or t not in group_of or ret not in mine: return None
        return (f'c.cpu->pc = 0x{t:X}u; F{group_of[t]}<Log>(c); '
                f'if (c.st == 0u && c.cpu->pc == 0x{ret:X}u && !c.cpu->pendingLoad) goto L{ret:X}; return;')
    if end == 'fall':
        w('    c.cpu->branchTarget = 0u;'); w('    ' + go(ins[-1] + 4))
    else:
        t = br[1]; static = t.startswith('0x'); nxt = ins[-1] + 4
        native = call(int(t[:-1], 16), nxt) if static and F(word(ins[-2]))[0] == 3 else None
        taken = f'c.cpu->branchTarget = {t}; ' + (native or (go(int(t[:-1], 16)) if static else f'c.cpu->pc = {t}; return;'))
        if br[0] == 'true': w(f'    {taken}')
        elif br[0] == 'false': w(f'    c.cpu->branchTarget = 0u; {go(nxt)}')
        else: w(f'    if ({br[0]}) {{ {taken} }}'); w(f'    c.cpu->branchTarget = 0u; {go(nxt)}')
    w('    }')
    return o


def generate(modules):
    entries, starts = find_entries(modules)
    groups = {}  # one C++ function per stretch between function starts
    for e in entries:
        i = bisect.bisect_right(starts, e) - 1
        groups.setdefault(starts[i] if i >= 0 else 0, []).append(e)
    group_of.update((e, gi) for gi, (g, es) in enumerate(sorted(groups.items())) for e in es)
    out = ['// Generated by make_iop.py from the game. Do not edit, do not publish.', '#include "iop_aot_rt.h"',
           '#pragma warning(disable : 4102 4189 4390)', 'namespace iopaot', '{']
    out += [f'template <bool Log> static void F{gi}(Ctx &c);' for gi in range(len(groups))]
    table = []
    for gi, (g, es) in enumerate(sorted(groups.items())):
        mine = set(es)
        out += ['template <bool Log>', f'static void F{gi}(Ctx &c)', '{']
        if g in mine:
            out.append(f'    if (c.cpu->pc == 0x{g:X}u) goto L{g:X};')
        out += ['    switch (c.cpu->pc)', '    {']
        out += [f'    case 0x{e:X}u: goto L{e:X};' for e in es] + ['    default: c.st = 2u; return;', '    }']
        for e in es:
            out += emit(e, mine)
            table.append((e, gi))
        out.append('}')
    out += ['const Entry kEntries[] = {'] + [f'    {{0x{e:X}u, {gi}u}},' for e, gi in sorted(table)]
    out += ['};', f'const uint32_t kEntryCount = {len(table)}u;', 'const Fn kFunctions[][2] = {']
    out += [f'    {{&F{gi}<false>, &F{gi}<true>}},' for gi in range(len(groups))]
    out += ['};', f'const uint32_t kFunctionCount = {len(groups)}u;', '}']
    return '\n'.join(out) + '\n', entries, len(groups)


def check_ram(path, modules):
    """For the developer: every code word of all modules against a dump of the running game's IOP memory."""
    with open(path, 'rb') as f:
        dump = f.read()
    bad = [p for m in modules for p in range(*m.text, 4) if dump[p:p + 4] != ram[p:p + 4]]
    total = sum(m.text[1] - m.text[0] for m in modules) // 4
    print(f'{path}: {total - len(bad)} of {total} code words equal' + (', first difference at 0x%X' % bad[0] if bad else ''))
    return not bad


def main():
    ap = argparse.ArgumentParser(description="Translates the game's sound modules from the disc files to C++.")
    ap.add_argument('--modules', required=True, help="folder with the disc's MODULES files (*.IRX)")
    ap.add_argument('--out', required=True, help='folder for iop_programs.cpp')
    ap.add_argument('--check-ram', action='append', default=[], metavar='DUMP',
                    help='compare the rebuilt code with a 2 MB dump of IOP memory (can be repeated)')
    args = ap.parse_args()

    if not os.path.isdir(args.modules):
        raise Error(f'folder not found: {args.modules}')
    files = {name.upper().split(';')[0]: name for name in os.listdir(args.modules)}
    modules = {}
    cursor = LOAD_BASE
    for name in LOAD_ORDER:
        if name + '.IRX' not in files:
            raise Error(f'{name}.IRX is missing in {args.modules}')
        modules[name] = Module(os.path.join(args.modules, files[name + '.IRX']), cursor)
        cursor = modules[name].end
    if modules['SDRV_IOP'].base != SDRV_BASE:
        raise Error(f"the sound driver would lie at 0x{modules['SDRV_IOP'].base:X} instead of 0x{SDRV_BASE:X}: another version of the game?")
    p = modules['FIO'].base + FIO_POLL_OFFSET
    if word(p) & 0xFFFF == FIO_POLL_FROM:
        setword(p, (word(p) & 0xFFFF0000) | FIO_POLL_TO)

    ok = all([check_ram(path, modules.values()) for path in args.check_ram])
    chosen = [modules[name] for name in TRANSLATE]
    RANGES.extend(m.text for m in chosen)
    HOOKS.update(SDRV_BASE + o for o in SDRV_HOOKS)
    text, entries, functions = generate(chosen)
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, 'iop_programs.cpp')
    with open(path + '.tmp', 'w', encoding='ascii', newline='\n') as f:
        f.write(text)
    os.replace(path + '.tmp', path)
    print(f'{path}: {functions} functions, {len(entries)} entry points')
    if not ok:
        raise Error('the rebuilt code differs from the memory dump')


if __name__ == '__main__':
    try:
        main()
    except Error as e:
        sys.exit(f'make_iop.py: {e}')
    except OSError as e:
        sys.exit(f'make_iop.py: {e}')
