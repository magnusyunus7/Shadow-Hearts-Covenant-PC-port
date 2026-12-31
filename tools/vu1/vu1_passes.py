"""Passes over the translated C++ that take out work nobody sees (same results, about 1.2 times as fast).

lean_flags: flags only where a program reads them. Per program: the graph of its nodes and a backward liveness
analysis of the MAC register and of the status register's current bits (0-3). Readers are FMEQ FMAND FMOR (MAC),
FSEQ FSAND FSOR (status) and every way out of the program, because there the interpreter takes over the whole state.
  * A MAC write that is overwritten before anybody reads it is removed.
  * A status write whose current bits are overwritten unread keeps only its sticky part (commitStickyD).
    Programs with FSSET keep all their status writes.
  * A calculation whose flags reach only such writes becomes fmacL, which does not work them out.
inline_plain, inline_lower: more instructions through inlined helpers of vu1_aot_rt.h.
"""
import re

RX_NODE = re.compile(r'^N(\d+): // pc')
RX_END = re.compile(r'^int P\d+\(vu1aot::Ctx &c\)$')
RX_GOTO = re.compile(r'goto N(\d+);')
RX_RETURN = re.compile(r'return (\d+);')
RX_FMAC = re.compile(r'vu1aot::fmacI<0x[0-9A-F]+u>\(c, [^,]+, (\d+)\);')
RX_MAC = re.compile(r'c\.st->mac = c\.flMac\[(\d+)\];')
RX_STATUS = re.compile(r'vu1aot::commitStatus\(c, (\d+)\);')
RX_LOWER = re.compile(r'vu1aot::lower[IT]<0x([0-9A-F]+)u>')
RX_BRANCH_BLOCK = re.compile(r'if \(lo\.taken\)|case \d+u?:|default:|if \(c\.kickActive\)')

FMAC, MAC, STATUS, READ_MAC, READ_STATUS, FSSET, EDGE, EXIT = range(8)
FLAG_EVENTS = (FMAC, MAC, STATUS, READ_MAC, READ_STATUS)


def line_events(line):
    """What a generated line does to the flags, in order: (kind, flag slot or next node)."""
    events = []
    if m := RX_FMAC.search(line):
        events.append((FMAC, int(m[1])))
    if m := RX_LOWER.search(line):
        hi = (int(m[1], 16) >> 25) & 0x7F
        if hi in (0x18, 0x1A, 0x1B):
            events.append((READ_MAC, 0))
        elif hi in (0x14, 0x16, 0x17):
            events.append((READ_STATUS, 0))
        elif hi == 0x15:
            events.append((FSSET, 0))
    if m := RX_MAC.search(line):
        events.append((MAC, int(m[1])))
    if m := RX_STATUS.search(line):
        events.append((STATUS, int(m[1])))
    events += [(EDGE, int(t)) for t in RX_GOTO.findall(line)]
    events += [(EXIT, 0) if int(r) < 2 else (EDGE, int(r) - 2) for r in RX_RETURN.findall(line)]
    return events


class Graph:
    """The nodes of one program: events[node] = [(line number, kind, argument)]."""

    def __init__(self, lines, first, last):
        self.events, self.opaque = {}, set()  # opaque: flag work inside a branch, left alone
        node, depth, blocks = None, 0, []
        for i in range(first, last):
            line = lines[i]
            if m := RX_NODE.match(line):
                node, depth, blocks = int(m[1]), 0, []
                self.events[node] = []
                continue
            if node is None:
                continue
            if line.startswith(('static ', 'int ')):
                node = None
                continue
            stripped = line.strip()
            if RX_BRANCH_BLOCK.fullmatch(stripped):
                blocks.append(None)  # opens at the next '{'
            if stripped == '{' and blocks and blocks[-1] is None:
                blocks[-1] = depth
            depth += line.count('{') - line.count('}')
            while blocks and blocks[-1] is not None and depth <= blocks[-1]:
                blocks.pop()
            events = line_events(line)
            if blocks and any(k in FLAG_EVENTS for k, _ in events):
                self.opaque.add(node)
            self.events[node] += [(i, k, x) for k, x in events]
        self.succ = {n: [x for _, k, x in ev if k == EDGE] for n, ev in self.events.items()}
        for n, ev in self.events.items():
            kinds = [k for _, k, _ in ev]
            if EDGE in kinds and any(k in FLAG_EVENTS for k in kinds[kinds.index(EDGE):]):
                self.opaque.add(n)

    def dead_writes(self, reader, write):
        """Lines of the writes of one kind whose value nobody reads."""
        def walk(n, dead=None):
            live = any(live_in[t] for t in self.succ[n])
            for i, k, _ in reversed(self.events[n]):
                if k in (EXIT, reader):
                    live = True
                elif k == write:
                    if not live and dead is not None:
                        dead.add(i)
                    live = False
            return live

        live_in = {n: n in self.opaque for n in self.events}
        nodes = [n for n in reversed(self.events) if n not in self.opaque]
        changed = True
        while changed:
            changed = False
            for n in nodes:
                if not live_in[n] and walk(n):
                    live_in[n] = changed = True
        dead = set()
        for n in nodes:
            walk(n, dead)
        return dead

    def reaches_dead_only(self, node, position, slot, dead):
        """The flags put into the slot at this place are only ever written by dead writes."""
        seen, stack = set(), [(node, position + 1)]
        while stack:
            at = n, start = stack.pop()
            if at in seen:
                continue
            seen.add(at)
            if n in self.opaque and start == 0:
                return False
            events, leaves = self.events[n][start:], False
            for q, (_, k, x) in enumerate(events):
                if k == EXIT or (k == FMAC and x == slot):
                    return False
                if k in (MAC, STATUS) and x == slot:  # written here: all writes of the slot must be dead
                    if any(x2 == slot and k2 in (MAC, STATUS) and i2 not in dead for i2, k2, x2 in events[q:]):
                        return False
                    leaves = True
                    break
                if k == EDGE:
                    leaves = True
                    stack.append((x, 0))
            if not leaves:
                return False
        return True


def lean_flags(source):
    lines = source.split('\n')
    result, first = list(lines), 0
    for last in [i for i, line in enumerate(lines) if RX_END.match(line)]:
        graph = Graph(lines, first, last)
        first = last + 1
        dead = graph.dead_writes(READ_MAC, MAC)
        if not any(k == FSSET for ev in graph.events.values() for _, k, _ in ev):
            dead |= graph.dead_writes(READ_STATUS, STATUS)
        for n, events in graph.events.items():
            if n in graph.opaque:
                continue
            for q, (i, k, x) in enumerate(events):
                if k == FMAC and graph.reaches_dead_only(n, q, x, dead):
                    result[i] = lines[i].replace('vu1aot::fmacI<', 'vu1aot::fmacL<')
                elif k == MAC and i in dead:
                    result[i] = None
                elif k == STATUS and i in dead:
                    result[i] = lines[i].replace('vu1aot::commitStatus(', 'vu1aot::commitStickyD(')
    return '\n'.join(line for line in result if line is not None)


def inline_plain(source):
    """MAX MINI ABS ITOF FTOI: all four lanes at once."""
    return source.replace('vu1aot::plainT<', 'vu1aot::plainV<')


def inline_lower(source):
    """FCEQ FCAND FCOR, and DIV MTIR MFP."""
    def replace(m):
        v = int(m[1], 16)
        hi, op, sp = (v >> 25) & 0x7F, v & 0x3F, (v & 3) | ((v >> 4) & 0x7C)
        if hi in (0x10, 0x12, 0x13) or (hi == 0x40 and op >= 0x3C and sp in (0x38, 0x3C, 0x64)):
            return f'vu1aot::lowerI<0x{m[1]}u>'
        return m[0]
    return re.sub(r'vu1aot::lowerT<0x([0-9A-F]+)u>', replace, source)


def leaner(source):
    return inline_lower(inline_plain(lean_flags(source)))
