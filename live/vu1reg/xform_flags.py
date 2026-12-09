"""xform_flags.py <in.cpp> <out.cpp>: flags only where needed (claude-vu1reg).

Post-pass over aot_gen output. Per program it builds the node graph (goto N<id>, return <id+2>)
and runs a backward liveness analysis of the MAC register and of the status register's current
bits (0-3). Readers: FMEQ/FMAND/FMOR (MAC), FSEQ/FSAND/FSOR (status), and every exit or handoff
(return 0/1), which hands the whole state, pending flag slots included, to the interpreter.

* A MAC commit whose value is overwritten before any reader is removed.
* A status commit whose current bits are overwritten before any reader keeps only its sticky
  part (commitStickyD). Programs with FSSET (commitSticky) are left alone.
* An FMAC whose flag slot reaches only such dead commits (no exit while it is pending) becomes
  fmacL: no MAC value, and while the status register's Z and S sticky bits are already set (the
  only bits the fast path can add) no status/sticky values either.
"""
import re, sys
from collections import defaultdict

src, dst = sys.argv[1], sys.argv[2]
lines = open(src, encoding='utf-8').read().split('\n')

RX_DISP = re.compile(r'^int (P\d+)\(vu1aot::Ctx &c\)$')
RX_NODE = re.compile(r'^N(\d+): // pc')
RX_GOTO = re.compile(r'goto N(\d+);')
RX_RET = re.compile(r'return (\d+);')
RX_ISSUE = re.compile(r'vu1aot::fmacI<(0x[0-9A-F]+u)>\(c, ([^,]+), (\d+)\);')
RX_CMAC = re.compile(r'c\.st->mac = c\.flMac\[(\d+)\];')
RX_CST = re.compile(r'vu1aot::commitStatus\(c, (\d+)\);')
RX_LOWER = re.compile(r'vu1aot::lower[IT]<0x([0-9A-F]+)u>')
RX_OTHER_FL = re.compile(r'flMac|flStatus|flSticky|commitSticky\(')

# segment into programs: [start, end) line ranges ending at each dispatcher
progs = []
start = 0
for i, l in enumerate(lines):
    m = RX_DISP.match(l)
    if m:
        progs.append((m.group(1), start, i))
        start = i + 1

stats = defaultdict(int)
rewrite = {}  # line index -> new text

for pname, a, b in progs:
    # nodes: id -> list of (line index, events)
    nodes = {}
    order = []
    cur = None
    depth = {}
    condDepth = {}
    condNodes = set()  # flag events inside a branch/case block: left alone
    for i in range(a, b):
        l = lines[i]
        m = RX_NODE.match(l)
        if m:
            cur = int(m.group(1))
            assert cur not in nodes, (pname, cur)
            nodes[cur] = []
            order.append(cur)
            continue
        if cur is None:
            continue
        if l.startswith('static ') or l.startswith('int '):
            cur = None
            continue
        st = l.strip()
        if st == 'if (lo.taken)' or re.match(r'case \d+u?:$', st) or st == 'default:' or st == 'if (c.kickActive)':
            condDepth.setdefault(cur, [])
            condDepth[cur].append(None)  # opens at the next '{'
        if st == '{' and condDepth.get(cur) and condDepth[cur][-1] is None:
            condDepth[cur][-1] = depth.get(cur, 0)
        depth[cur] = depth.get(cur, 0) + l.count('{') - l.count('}')
        while condDepth.get(cur) and condDepth[cur][-1] is not None and depth[cur] <= condDepth[cur][-1]:
            condDepth[cur].pop()
        inCond = bool(condDepth.get(cur))
        ev = []
        m = RX_ISSUE.search(l)
        if m: ev.append(('I', int(m.group(3))))
        m = RX_LOWER.search(l)
        if m:
            hi = (int(m.group(1), 16) >> 25) & 0x7F
            if hi in (0x18, 0x1A, 0x1B): ev.append(('RM', 0))
            if hi in (0x14, 0x16, 0x17): ev.append(('RS', 0))
            if hi == 0x15: ev.append(('FSSET', 0))
        m = RX_CMAC.search(l)
        if m: ev.append(('CM', int(m.group(1))))
        m = RX_CST.search(l)
        if m: ev.append(('CS', int(m.group(1))))
        if 'commitSticky(' in l: ev.append(('FSSET', 0))
        if re.search(r'c\.flStatus\[\d+\] = lo\.imm', l): ev.append(('FSSET', 0))
        for g in RX_GOTO.findall(l): ev.append(('E', int(g)))
        for r in RX_RET.findall(l):
            r = int(r)
            if 'rc < 2' in l or 'return rc' in l:
                continue
            ev.append(('X', 0) if r < 2 else ('E', r - 2))
        if not ev and RX_OTHER_FL.search(l) and 'c.st->mac' not in l:
            raise SystemExit(f'{pname} N{cur}: unhandled flag use: {l.strip()}')
        if inCond and any(k in ('I', 'CM', 'CS', 'RM', 'RS') for k, _ in ev):
            condNodes.add(cur)
        nodes[cur].append((i, ev))
    if any(e[0] == 'FSSET' for n in nodes.values() for _, evs in n for e in evs):
        stats['programs with FSSET (status left alone)'] += 1
        noStatus = True
    else:
        noStatus = False
    # flatten per node: list of (line, kind, arg); check edges come after the last state event
    flat = {}
    succ = {}
    opaque = set(condNodes)
    for nid, items in nodes.items():
        f = [(i, k, x) for i, evs in items for k, x in evs]
        flat[nid] = f
        succ[nid] = [x for _, k, x in f if k == 'E']
        seenEdge = False
        for _, k, x in f:
            if k == 'E': seenEdge = True
            elif seenEdge and k in ('I', 'CM', 'CS', 'RM', 'RS'):
                opaque.add(nid)  # branches inside the node (kick-wait stalls): left alone
        for t in succ[nid]:
            assert t in nodes, (pname, nid, t)

    def backward(readKinds, killKind):
        live_in = {n: False for n in nodes}
        changed = True
        while changed:
            changed = False
            for nid in reversed(order):
                if nid in opaque:
                    if not live_in[nid]:
                        live_in[nid] = True; changed = True
                    continue
                live = any(live_in[t] for t in succ[nid])
                for _, k, x in reversed(flat[nid]):
                    if k == 'X' or k in readKinds: live = True
                    elif k == killKind: live = False
                if live != live_in[nid]:
                    live_in[nid] = live; changed = True
        dead = set()
        for nid in nodes:
            if nid in opaque:
                continue
            live = any(live_in[t] for t in succ[nid])
            for i, k, x in reversed(flat[nid]):
                if k == 'X' or k in readKinds: live = True
                elif k == killKind:
                    if not live: dead.add(i)
                    live = False
        return dead

    deadMac = backward(('RM',), 'CM')
    deadSt = set() if noStatus else backward(('RS',), 'CS')

    # issues: forward search for the slot's commit point
    def lite(nid, pos, j):
        seen = set()
        stack = [(nid, pos + 1)]
        while stack:
            n, p = stack.pop()
            if (n, p) in seen: continue
            seen.add((n, p))
            if n in opaque and p == 0:
                return False
            f = flat[n]
            hit = False
            for q in range(p, len(f)):
                i, k, x = f[q]
                if k == 'X': return False
                if k == 'I' and x == j: return False
                if k in ('CM', 'CS') and x == j:
                    # the commit point: every commit of slot j in this node must be dead
                    for i2, k2, x2 in f[q:]:
                        if x2 == j and k2 == 'CM' and i2 not in deadMac: return False
                        if x2 == j and k2 == 'CS' and i2 not in deadSt: return False
                    hit = True
                    break
                if k == 'E':
                    stack.append((x, 0))
            if not hit and not any(k == 'E' for _, k, _ in f[p:]) and not any(k == 'X' for _, k, _ in f[p:]):
                return False  # falls off a node with no edge: be safe
        return True

    stats['opaque nodes'] += len(opaque)
    stats['  of them with flag events in branch blocks'] += len(condNodes)
    for nid in order:
        if nid in opaque:
            continue
        for q, (i, k, x) in enumerate(flat[nid]):
            if k == 'I':
                stats['fmac'] += 1
                needMac = needSt = True
                if lite(nid, q, x):
                    rewrite[i] = lines[i].replace('vu1aot::fmacI<', 'vu1aot::fmacL<')
                    stats['fmac -> fmacL'] += 1
            elif k == 'CM':
                stats['mac commits'] += 1
                if i in deadMac:
                    rewrite[i] = None
                    stats['mac commits removed'] += 1
            elif k == 'CS':
                stats['status commits'] += 1
                if i in deadSt:
                    rewrite[i] = lines[i].replace('vu1aot::commitStatus(', 'vu1aot::commitStickyD(')
                    stats['status commits -> sticky only'] += 1

out = []
for i, l in enumerate(lines):
    if i in rewrite:
        if rewrite[i] is not None:
            out.append(rewrite[i])
    else:
        out.append(l)
open(dst, 'w', encoding='utf-8').write('\n'.join(out))
print('programs', len(progs))
for k, v in stats.items():
    print(f'  {k}: {v}')
