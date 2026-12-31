"""Translates one VU1 microprogram into C++ (the helpers it calls are in vu1_aot_rt.h).

The translator walks the program from its entry with an abstract copy of the interpreter's pipeline: for every
queued result (VF, VI, ACC, flags, Q, P, stores) only its register and the number of cycles until it is written.
Each distinct (address, pipeline state) becomes one labelled block ("node") of straight C++; equal states
share a block, so loops close. The generated code writes every result in the same cycle as the interpreter does,
and hands a run back to the interpreter ("handoff") where it cannot go on: cycle budget used up, unknown jump
target, reserved instruction, D or T bit.
"""
from collections import deque

from vu1_decode import (BRANCH, EFU, FDIV, NOP_LOWER, XGKICK, decode_pair, dest, fd, ft, imm11, is_fmac, special)

CODE_SIZE = 0x4000
PC_MASK = 0x3FFF
MAX_NODES = 12000
CHUNK = 48       # blocks per C++ function: gotos inside, a small dispatch loop between them
MAX_SPAN = 64    # cycles one budget check may cover
MAX_JR_TARGETS = 64
DYNAMIC_PC = 0xFFFFFFFF

FNV_START, FNV_PRIME = 14695981039346656037, 1099511628211


def fnv(data, h=FNV_START):
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return h


def hex_u(v):
    return f'0x{v:X}u'


class State:
    """Address, branch state and pipeline; 'rel' = cycles until the result is written."""

    def __init__(self):
        self.pc = self.br_target = 0
        self.br_pending = self.br_delay = self.br_dyn = 0
        self.ebit = self.drain = self.bk_valid = self.bk_reg = self.efu_busy = 0
        self.vf = []               # (slot, reg, lanes, rel), by slot
        self.vi = []               # (slot, reg, rel), by slot
        self.acc = []              # (slot, lanes, rel), by slot
        self.flags = [None] * 8    # (rel, mac, status, sticky, clip)
        self.fdiv = 0              # rel, 0 = empty
        self.efu = [0] * 2         # rel, 0 = empty
        self.stores = [0] * 8      # rel, 0 = empty

    def copy(self):
        # Entries are never changed in place, so copying the lists is enough.
        new = State.__new__(State)
        new.__dict__ = {k: v[:] if isinstance(v, list) else v for k, v in self.__dict__.items()}
        return new

    def key(self):
        return (self.pc, self.br_target, self.br_pending, self.br_delay, self.br_dyn, self.ebit, self.drain,
                self.bk_valid, self.bk_reg, self.efu_busy, tuple(self.vf), tuple(self.vi), tuple(self.acc),
                tuple(self.flags), self.fdiv, tuple(self.efu), tuple(self.stores))

    def max_rel(self):
        return max([self.drain, self.fdiv, *self.efu, *self.stores, *(e[3] for e in self.vf),
                    *(e[2] for e in self.vi), *(e[2] for e in self.acc), *(f[0] for f in self.flags if f)])

    def advance(self, cycles, out):
        """Emit every write that falls due in the next cycles, in the interpreter's order."""
        for t in range(1, cycles + 1):
            for j, f in enumerate(self.flags):
                if not f or f[0] != t:
                    continue
                _, mac, status, sticky, clip = f
                if mac:
                    out.append(f'  c.st->mac = c.flMac[{j}];\n')
                if status:
                    out.append(f'  vu1aot::commitStatus(c, {j});\n')
                if sticky:
                    out.append(f'  vu1aot::commitSticky(c, {j});\n')
                if clip:
                    out.append(f'  c.st->clip = c.flClip[{j}];\n')
            if self.fdiv == t:
                out.append('  vu1aot::commitQ(c);\n')
            for j, rel in enumerate(self.efu):
                if rel == t:
                    out.append(f'  c.st->p = c.efuVal[{j}];\n')
            for j, rel in enumerate(self.stores):
                if rel == t:
                    out.append(f'  vu1aot::commitStore(c, {j}, c.cycle + {t}u);\n')
            for slot, reg, lanes, rel in self.vf:
                if rel == t:
                    out.append(f'  vu1aot::blend(c.st->vf[{reg}], c.vfv[{slot}], {lanes});\n')
            for slot, reg, rel in self.vi:
                if rel == t:
                    out.append(f'  c.st->vi[{reg}] = static_cast<int16_t>(c.viv[{slot}]);\n')
            for slot, lanes, rel in self.acc:
                if rel == t:
                    out.append(f'  vu1aot::blend(c.st->acc, c.accv[{slot}], {lanes});\n')
        k = cycles
        self.vf = [(*e[:3], e[3] - k) for e in self.vf if e[3] > k]
        self.vi = [(*e[:2], e[2] - k) for e in self.vi if e[2] > k]
        self.acc = [(*e[:2], e[2] - k) for e in self.acc if e[2] > k]
        self.flags = [(f[0] - k, *f[1:]) if f and f[0] > k else None for f in self.flags]
        self.fdiv = max(0, self.fdiv - k)
        self.efu = [max(0, r - k) for r in self.efu]
        self.stores = [max(0, r - k) for r in self.stores]
        self.drain = max(0, self.drain - k)
        self.efu_busy = max(0, self.efu_busy - k)

    def add_vf(self, reg, lanes, rel, slot):
        # Lanes that an older queued write would set are dropped from it.
        old = [(s, r, l & ~lanes if r == reg else l, c) for s, r, l, c in self.vf]
        self.vf = sorted([e for e in old if e[2]] + [(slot, reg, lanes, rel)])
        self.drain = max(self.drain, rel)

    def step_pc(self, pc, set_branch=False, target=0, dynamic=False):
        """The address after the pair at pc. True: it is the run-time target of a JR."""
        if set_branch:
            self.br_pending, self.br_delay = 1, 1
            self.br_target, self.br_dyn = (0, 1) if dynamic else (target, 0)
        next_pc, jump_dynamic = (pc + 8) & PC_MASK, False
        if self.br_pending:
            if self.br_delay == 0:
                jump_dynamic = bool(self.br_dyn)
                next_pc = self.br_target & PC_MASK
                self.br_pending = self.br_dyn = self.br_target = 0
            else:
                self.br_delay -= 1
        self.pc = next_pc
        return jump_dynamic

    def handoff_init(self, dynamic_pc):
        """Initializer of vu1aot::Handoff: the whole pipeline, for the interpreter to go on from."""
        def rows(items):
            return '{' + ''.join('{' + ','.join(map(str, r)) + '},' for r in items) + '}'
        flags = [(j, *f) for j, f in enumerate(self.flags) if f]
        stores = [(j, r) for j, r in enumerate(self.stores) if r]
        efu = [(j, r) for j, r in enumerate(self.efu) if r]
        head = [f'{DYNAMIC_PC if dynamic_pc else self.pc}u', f'{self.br_target}u', self.br_pending, self.br_delay, self.br_dyn,
                self.ebit, self.drain, len(self.vf), len(self.vi), len(self.acc), len(flags), len(stores), len(efu),
                int(self.fdiv > 0), self.fdiv, self.efu_busy, self.bk_valid, self.bk_reg]
        lists = [rows((reg, lanes, rel, slot) for slot, reg, lanes, rel in self.vf),
                 rows((reg, rel, slot) for slot, reg, rel in self.vi),
                 rows((lanes, rel, slot) for slot, lanes, rel in self.acc), rows(flags), rows(stores), rows(efu)]
        return '{' + ', '.join([*map(str, head), *lists]) + '}'


def free_slot(used, count, what):
    for k in range(count):
        if k not in used:
            return k
    raise ValueError(f'no free {what} slot')


def free_index(entries, what):
    return free_slot({j for j, e in enumerate(entries) if e}, len(entries), what)


INLINE_LOWER = {0x00, 0x01, 0x04, 0x05, 0x08, 0x09, 0x20, 0x21, *range(0x28, 0x30)}


def inline_lower(lo):
    """Loads, stores, integer and branch instructions go through the force-inlined helper."""
    hi, op = (lo >> 25) & 0x7F, lo & 0x3F
    if hi != 0x40:
        return hi in INLINE_LOWER
    return op in (0x30, 0x31, 0x32, 0x34, 0x35) or (op >= 0x3C and special(lo) in (0x30, 0x31, 0x34, 0x35))


class Node:
    def __init__(self, state):
        self.state = state
        self.code = []     # strings, ('jump', node) and ('budget', node)
        self.succ = []
        self.stall = 0
        self.kick = False          # XGKICK: waits a number of cycles known only at run time
        self.limit_change = False  # writes a store or starts XGKICK: the budget may shrink
        self.handoff = ''          # hand back at this node, before its stall


class Translator:
    def __init__(self, code, entry, name, extra_jr=()):
        """code: the 16 KB of VU1 program memory. extra_jr: JR targets no BAL or JALR in it accounts for."""
        self.pairs = [decode_pair(int.from_bytes(code[a:a + 4], 'little'), int.from_bytes(code[a + 4:a + 8], 'little'))
                      for a in range(0, CODE_SIZE, 8)]
        self.entry, self.name = entry, name
        returns = {(k * 8 + 16) & PC_MASK for k, p in enumerate(self.pairs)
                   if not p.i and (p.lower >> 25) & 0x7F in (0x21, 0x25)}
        self.jr_targets = sorted(returns | set(extra_jr))
        self.ids, self.nodes = {}, []
        self.handoffs, self.handoff_code = {}, []
        start = State()
        start.pc = entry
        self.node(start)
        done = 0
        while done < len(self.nodes):
            self.emit(done)
            done += 1
        self.covered = sorted({n.state.pc for n in self.nodes})
        self.body = self.assemble()
        key = fnv(entry.to_bytes(4, 'little'))
        for pc in self.covered:  # a program is known by the words it can execute
            key = fnv(code[pc:pc + 8], fnv(pc.to_bytes(4, 'little'), key))
        self.key = key

    def node(self, state):
        key = state.key()
        if key not in self.ids:
            self.ids[key] = len(self.nodes)
            self.nodes.append(Node(state.copy()))
            if len(self.nodes) > MAX_NODES:
                raise ValueError('too many pipeline states')
        return self.ids[key]

    def handoff(self, state, dynamic_pc=False):
        init = state.handoff_init(dynamic_pc)
        if init not in self.handoffs:
            self.handoffs[init] = f'{self.name}H{len(self.handoffs)}'
            self.handoff_code.append(f'const vu1aot::Handoff {self.handoffs[init]} = {init};\n')
        return f'{{ c.handoff = &{self.handoffs[init]}; return 1; }}'

    def jump(self, node, state, indent, end='\n'):
        target = self.node(state)
        node.succ.append(target)
        node.code += [indent, ('jump', target), end]

    # One node: the pair at state.pc.
    def emit(self, number):
        node = self.nodes[number]
        s, out = node.state.copy(), node.code
        pc = s.pc
        p = self.pairs[pc // 8]
        U, L, up, lo = p.U, p.L, p.upper, p.lower
        out.append(f'N{number}: // pc {hex_u(pc)}\n{{\n')

        # A write to VF0 by the upper half, which the lower half would see: left to the interpreter.
        op, sp = up & 0x3F, special(up)
        raw_reg = fd(up) if op <= 0x2F else ft(up) if op >= 0x3C and (0x10 <= sp <= 0x17 or sp == 0x1D) else -1
        if U.reserved or L.reserved or (not p.i and raw_reg == 0 and dest(up) and L.vf_read_lanes(0)):
            out.append(f'  {self.handoff(s)}\n}}\n')
            return
        if p.d:
            out.append(f'  if (c.st->dBitEnabled) {self.handoff(s)}\n')
        if p.t:
            out.append(f'  if (c.st->tBitEnabled) {self.handoff(s)}\n')

        node.stall = self.stall(s, U, L)
        node.handoff = self.handoff(s)
        out.append(('budget', number))
        s.advance(node.stall, out)
        if node.stall:
            out.append(f'  c.cycle += {node.stall}u;\n')
        node.kick = L.pipeline == XGKICK
        if node.kick:
            self.emit_kick_wait(node, s)
        out.append('  {\n')
        upper_flags = self.emit_upper(s, p, out)
        if p.i:
            out.append(f'    c.st->i = vu1aot::normOp(std::bit_cast<float>({hex_u(lo)}));\n')
        branch = self.emit_lower(s, p, pc, upper_flags, out)
        if U.acc_write:
            slot = self.upper_slot
            old = [(k, lanes & ~U.acc_write, rel) for k, lanes, rel in s.acc]
            s.acc = sorted([e for e in old if e[1]] + [(slot, U.acc_write, 1)])
            s.drain = max(s.drain, 1)
        s.advance(1, out)
        out.append('    c.cycle += 1u;\n')

        ending = bool(s.ebit)
        if p.e:
            s.ebit = 1
        self.emit_next(node, s, pc, ending, branch)
        out.append('  }\n}\n')
        text = ''.join(x for x in out if isinstance(x, str))
        node.limit_change = 'commitStore' in text or 'kickStart' in text

    @staticmethod
    def stall(s, U, L):
        waits = [0]
        for u in (U, L):
            for reg, lanes in u.vf_read:
                waits += [rel for _, r, live, rel in s.vf if r == reg and live & lanes]
            waits += [rel for _, r, rel in s.vi if u.vi_read >> r & 1]
            waits += [rel for _, live, rel in s.acc if live & u.acc_read]
        if L.pipeline == FDIV or L.wait_q:
            waits.append(s.fdiv)
        if L.pipeline == EFU:
            waits.append(s.efu_busy)
        if L.wait_p:
            waits += s.efu
        return max(waits)

    def emit_kick_wait(self, node, s):
        """XGKICK waits until a transfer that is still running has ended."""
        out = node.code
        out.append('  if (c.kickActive)\n  {\n'
                   '    const uint64_t e = c.kickPredictEnd(c);\n'
                   f'    if (e > c.cycle && e >= c.limit) {self.handoff(s)}\n'
                   '    c.kickAdvance(c, e);\n'
                   '    if (e > c.cycle)\n    {\n'
                   '      const uint64_t d = e - c.cycle;\n')
        pending = s.max_rel()
        if pending:
            out.append('      switch (d)\n      {\n')
            for d in range(1, pending + 1):
                t = s.copy()
                out.append(f'      case {d}:\n      {{\n' if d < pending else '      default:\n      {\n')
                t.advance(d, out)
                out.append('        c.cycle = e;\n')
                self.jump(node, t, '        ', '\n      }\n')
            out.append('      }\n')
        else:
            out.append('      c.cycle = e;\n')
        out.append('    }\n  }\n')

    def emit_upper(self, s, p, out):
        """The upper half's calculation; its result waits in a slot. Returns the flag slots it used."""
        U, up = p.U, p.upper
        self.upper_slot, target = -1, 'vu1aot::t_discard'
        if U.vf_write[0]:
            self.upper_slot = free_slot({e[0] for e in s.vf}, 16, 'VF')
            target = f'c.vfv[{self.upper_slot}]'
        elif U.acc_write:
            self.upper_slot = free_slot({e[0] for e in s.acc}, 4, 'ACC')
            target = f'c.accv[{self.upper_slot}]'
        flags = []
        op = up & 0x3F
        if is_fmac(up):
            f = -1
            if dest(up):
                f = free_index(s.flags, 'flag')
                s.flags[f] = (4, 1, 1, 0, 0)
                flags.append(f)
            out.append(f'    vu1aot::fmacI<{hex_u(up)}>(c, {target}, {f});\n')
        elif op >= 0x3C and special(up) == 0x1F:  # CLIP
            f = free_index(s.flags, 'flag')
            out.append(f'    c.workingClip = ((c.workingClip << 6) | vu1aot::clipT<{hex_u(up)}>(c)) & 0xFFFFFFu;\n'
                       f'    c.flClip[{f}] = c.workingClip;\n')
            s.flags[f] = (4, 0, 0, 0, 1)
            flags.append(f)
        elif U.vf_write[0]:  # MAX MINI ABS ITOF FTOI
            out.append(f'    vu1aot::plainT<{hex_u(up)}>(c, {target});\n')
        return flags

    def emit_lower(self, s, p, pc, upper_flags, out):
        """The lower half. Returns None or (kind, target): 'jump', 'cond' or 'dynamic'."""
        U, L, lo = p.U, p.L, p.lower
        def queue_upper():
            if U.vf_write[0]:
                s.add_vf(*U.vf_write, U.latency, self.upper_slot)
        if p.i or lo in (0, NOP_LOWER):
            queue_upper()
            s.bk_valid = s.bk_reg = 0
            return None
        hi, sp = (lo >> 25) & 0x7F, special(lo) if (lo >> 25) == 0x40 and lo & 0x3F >= 0x3C else -1
        written_vi = L.vi_write.bit_length() - 1 if L.vi_write else 0
        keep_old_vi = written_vi and L.delays_branch_read
        out.append('    vu1aot::LowerOut lo;\n'
                   f'    vu1aot::{"lowerI" if inline_lower(lo) else "lowerT"}<{hex_u(lo)}>(c, {pc}u, '
                   f'{s.bk_reg if s.bk_valid else 0}, lo);\n')
        if keep_old_vi:
            out.append(f'    const int32_t oldVi = c.st->vi[{written_vi}];\n')
        queue_upper()  # the upper half's result is queued first
        if p.lower_vf:
            slot = free_slot({e[0] for e in s.vf}, 16, 'VF')
            out.append(f'    _mm_store_ps(c.vfv[{slot}], _mm_load_ps(lo.vf));\n')
            s.add_vf(*L.vf_write, L.latency, slot)
        if written_vi:
            s.vi = [e for e in s.vi if e[1] != written_vi]
            slot = free_slot({e[0] for e in s.vi}, 8, 'VI')
            rel = L.vi_latency or L.latency
            out.append(f'    c.viv[{slot}] = lo.vi;\n')
            s.vi = sorted(s.vi + [(slot, written_vi, rel)])
            s.drain = max(s.drain, rel)
        if hi in (0x01, 0x05) or sp in (0x35, 0x37, 0x3F):  # SQ ISW SQI SQD ISWR
            k = free_index(s.stores, 'store')
            out.append(f'    c.stAddr[{k}] = lo.addr; c.stMask[{k}] = {dest(lo)}; _mm_store_si128(reinterpret_cast<__m128i *>'
                       f'(c.stWords[{k}]), _mm_load_si128(reinterpret_cast<const __m128i *>(lo.words)));\n')
            s.stores[k] = 1
        if sp in (0x38, 0x39, 0x3A):  # DIV SQRT RSQRT
            out.append('    c.fdivVal = lo.q; c.fdivDi = lo.qDi;\n')
            s.fdiv = L.latency
        if L.pipeline == EFU and not L.wait_p:
            k = free_index(s.efu, 'EFU')
            out.append(f'    c.efuVal[{k}] = lo.p;\n')
            s.efu[k], s.efu_busy = L.latency, L.latency - 1
        if hi in (0x11, 0x15):  # FCSET FSSET: replaces what the upper half would write
            for j in upper_flags:
                rel, mac, status, sticky, clip = s.flags[j]
                s.flags[j] = (rel, mac, status, sticky, 0) if hi == 0x11 else (rel, mac, 0, sticky, clip)
            f = free_index(s.flags, 'flag')
            if hi == 0x11:
                out.append(f'    c.workingClip = lo.imm; c.flClip[{f}] = c.workingClip;\n')
                s.flags[f] = (4, 0, 0, 0, 1)
            else:
                out.append(f'    c.flStatus[{f}] = lo.imm & 0xFC0u;\n')
                s.flags[f] = (4, 0, 0, 1, 0)
        if L.pipeline == XGKICK:
            out.append('    c.kickStart(c, lo.addr);\n')
        branch = None
        if L.pipeline == BRANCH:
            target = (pc + 8 + imm11(lo) * 8) & PC_MASK
            if hi >= 0x28:
                out.append('    if (lo.taken) c.st->branchTarget = lo.target;\n')
                branch = 'cond', target
            else:
                out.append('    c.st->branchTarget = lo.target;\n')
                branch = ('jump', target) if hi in (0x20, 0x21) else ('dynamic', 0)
        # The next pair's branch still sees the old value of this VI register.
        s.bk_valid = s.bk_reg = 0
        if keep_old_vi:
            out.append('    c.bk = oldVi;\n')
            s.bk_valid, s.bk_reg = 1, written_vi
        return branch

    def emit_next(self, node, s, pc, ending, branch):
        out = node.code

        def finish(indent, *branch_args):
            t = s.copy()
            dynamic = t.step_pc(pc, *branch_args)
            if ending:
                t.ebit = 0
                self.emit_end(t, out, dynamic)
            elif dynamic:
                out.append(f'{indent}{self.handoff(t, True)}\n')
            else:
                self.jump(node, t, indent)

        kind, target = branch or (None, 0)
        if kind == 'cond':
            out.append('    if (lo.taken)\n    {\n')
            finish('      ', True, target)
            out.append('    }\n')
            finish('    ')
        elif kind == 'dynamic':
            if 0 < len(self.jr_targets) <= MAX_JR_TARGETS:
                out.append('    switch (lo.target)\n    {\n')
                for t in self.jr_targets:
                    out.append(f'    case {t}u:\n    {{\n')
                    finish('      ', True, t)
                    out.append('    }\n')
                out.append('    default: break;\n    }\n')
            out.append('    c.dynTarget = lo.target;\n')
            finish('    ', True, 0, True)
        elif kind == 'jump':
            finish('    ', True, target)
        else:
            finish('    ')

    @staticmethod
    def emit_end(s, out, dynamic):
        """End of the program (the pair after the E bit): write everything that is still queued."""
        rest = s.max_rel()
        s.copy().advance(rest, out)
        out.append(f'  {{\n    uint64_t end = c.cycle + {rest}u;\n'
                   '    if (c.kickActive) { const uint64_t e = c.kickPredictEnd(c); c.kickAdvance(c, e); if (e > end) end = e; }\n'
                   '    c.cycle = end;\n'
                   f'    c.st->pc = {"c.dynTarget" if dynamic else str(s.pc) + "u"};\n'
                   f'    c.st->branchPending = {"true" if s.br_pending else "false"};\n'
                   f'    c.st->branchDelay = {s.br_delay}u;\n'
                   '    return 0;\n  }\n')

    def budget_checks(self):
        """Which nodes compare the cycle count with the budget: {node: cycles its check covers}.

        One check covers every node up to the next one; handing back a little early is exact, only slower.
        """
        nodes = self.nodes
        check = [False] * len(nodes)
        check[0] = True
        for v, node in enumerate(nodes):
            if node.kick:
                check[v] = True
            if node.kick or node.limit_change:
                for t in node.succ:
                    check[t] = True
        # Every loop gets one: the targets of back edges in a depth-first walk.
        colour = [0] * len(nodes)
        for root in range(len(nodes)):
            if colour[root]:
                continue
            colour[root], stack = 1, [(root, iter(nodes[root].succ))]
            while stack:
                v, rest = stack[-1]
                t = next(rest, None)
                if t is None:
                    colour[v] = 2
                    stack.pop()
                elif colour[t] == 1:
                    check[t] = True
                elif colour[t] == 0:
                    colour[t] = 1
                    stack.append((t, iter(nodes[t].succ)))
        # Longest way from each check to the nodes it covers; a node too far away becomes a check itself.
        bound, changed = {}, True
        while changed:
            changed = False
            for v in range(len(nodes)):
                if not check[v]:
                    continue
                longest, queue = {v: 0}, deque([v])
                while queue:
                    u = queue.popleft()
                    if nodes[u].kick:
                        continue  # what follows a kick is a check
                    d = longest[u] + nodes[u].stall + 1
                    for t in nodes[u].succ:
                        if not check[t] and d > longest.get(t, -1):
                            longest[t] = d
                            queue.append(t)
                for t, d in longest.items():
                    if t != v and d > MAX_SPAN:
                        check[t] = changed = True
                bound[v] = max(d + nodes[t].stall for t, d in longest.items())
        return bound

    def assemble(self):
        nodes, name = self.nodes, self.name
        # Depth-first order, first successor first: most jumps stay inside their chunk.
        order, seen = [], set()
        for root in range(len(nodes)):
            stack = [root]
            while stack:
                v = stack.pop()
                if v not in seen:
                    seen.add(v)
                    order.append(v)
                    stack += [t for t in reversed(nodes[v].succ) if t not in seen]
        chunk_of = {v: i // CHUNK for i, v in enumerate(order)}
        bound = self.budget_checks()

        def text(v):
            for part in nodes[v].code:
                if isinstance(part, str):
                    yield part
                elif part[0] == 'jump':
                    t = part[1]
                    yield f'goto N{t};' if chunk_of[t] == chunk_of[v] else f'return {t + 2};'
                elif v in bound:
                    yield f'  if (c.cycle + {bound[v]}u >= c.limit) {nodes[v].handoff}\n'

        out = []
        chunks = [order[i:i + CHUNK] for i in range(0, len(order), CHUNK)]
        for k, chunk in enumerate(chunks):
            out.append(f'static int {name}C{k}(vu1aot::Ctx &c, int n)\n{{\n  uint64_t cyc = c.cycle;\n  switch (n)\n  {{\n')
            out += [f'  case {v}: goto N{v};\n' for v in chunk]
            out.append('  default: __assume(0);\n  }\n')
            # The cycle counter is a local in each chunk, written back before a kick and before every return.
            code = ''.join(x for v in chunk for x in text(v))
            code = code.replace('c.cycle', 'cyc').replace('c.kickStart(c,', 'c.cycle = cyc; c.kickStart(c,')
            out.append(code.replace('return ', 'c.cycle = cyc; return ') + '}\n\n')
        out.append(f'static int (*const {name}T[])(vu1aot::Ctx &, int) = {{'
                   + ', '.join(f'{name}C{k}' for k in range(len(chunks))) + '};\n')
        out.append(f'static const uint16_t {name}K[] = {{' + ','.join(str(chunk_of[v]) for v in range(len(nodes))) + '};\n\n')
        out.append(f'int {name}(vu1aot::Ctx &c)\n{{\n  int n = 0;\n  for (;;)\n  {{\n'
                   f'    const int rc = {name}T[{name}K[n]](c, n);\n'
                   '    if (rc < 2)\n      return rc;\n    n = rc - 2;\n  }\n}\n\n')
        return ''.join(out)

    def source(self):
        """The program's C++: its words (the runtime compares them with VU1 memory), handoffs and code."""
        words = ''.join(f'  {{{pc // 8}, {hex_u(self.pairs[pc // 8].lower)}, {hex_u(self.pairs[pc // 8].upper)}}},\n'
                        for pc in self.covered)
        return (f'// entry {hex_u(self.entry)}: {len(self.nodes)} blocks, {len(self.covered)} pairs\n'
                f'const vu1aot::ProgramWord {self.name}W[] = {{\n{words}}};\n' + ''.join(self.handoff_code) + self.body)
