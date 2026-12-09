# xform_regs.py <in.cpp> <out.cpp>: pending VF/ACC results also kept in locals.
#
# The translator stages every VF/ACC result in a slot (c.vfv[k] / c.accv[k]) and copies it into the
# register when it commits (blend). Here each chunk function gets one local per slot it uses, loaded
# from the slot on entry; every write of a slot also sets its local (write-through: the slot keeps the
# same value, so handoffs and other chunks, which read the slots, are unaffected); and every commit
# blends from the local. A local therefore always equals its slot within a chunk call, and a commit
# no longer waits for a store and reload of the slot.
#
# Any other use of a slot stops the script.
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
prune = '--prune' in sys.argv[3:]
lines = open(src, encoding='utf-8').read().split('\n')

# --prune: a program's dispatcher (int Pn(Ctx &)) starts at node 0 and moves between chunks only
# through 'return <node + 2>', so every other 'case' of a chunk's entry switch is dead. Without them
# the compiler sees straight-line code between nodes and can keep pending results in registers.
targets = {}
if prune:
    cur = None
    for l in lines:
        m = re.match(r'^static int (P\d+)C\d+\(vu1aot::Ctx &c, int n\)$', l)
        if m:
            cur = m.group(1)
            targets.setdefault(cur, {0})
        elif re.match(r'^int P\d+\(vu1aot::Ctx &c\)$', l):
            cur = None
        elif cur:
            for v in re.findall(r'return (\d+);', l):
                if int(v) >= 2:
                    targets[cur].add(int(v) - 2)
case_re = re.compile(r'^  case (\d+): goto N(\d+);$')

chunk_re = re.compile(r'^static int (P\d+C\d+)\(vu1aot::Ctx &c, int n\)$')
slot_re = re.compile(r'c\.(vfv|accv)\[(\d+)\]')
issue_re = re.compile(r'^(\s*)vu1aot::(fmacL|fmacI|plainV)<(0x[0-9A-F]+u)>\(c, c\.(vfv|accv)\[(\d+)\](, -?\d+)?\);$')
lowvf_re = re.compile(r'^(\s*)_mm_store_ps\(c\.vfv\[(\d+)\], _mm_load_ps\(lo\.vf\)\);$')
blend_re = re.compile(r'^(\s*)vu1aot::blend\(c\.st->(vf\[\d+\]|acc), c\.(vfv|accv)\[(\d+)\], (\d+)\);$')


def local(kind, k):
    return ('V' if kind == 'vfv' else 'A') + k


out = []
i = 0
stats = dict(chunks=0, issues=0, lower=0, commits=0)
while i < len(lines):
    m = chunk_re.match(lines[i])
    if not m:
        if slot_re.search(lines[i]):
            raise SystemExit(f'slot outside a chunk function at line {i + 1}: {lines[i]}')
        out.append(lines[i])
        i += 1
        continue
    # Chunk function: header, '{', '  uint64_t cyc = c.cycle;', body up to the closing '}' line.
    j = i + 1
    assert lines[j] == '{' and lines[j + 1] == '  uint64_t cyc = c.cycle;', (m.group(1), lines[j:j + 2])
    depth, end = 0, j
    while True:
        depth += lines[end].count('{') - lines[end].count('}')
        if depth == 0:
            break
        end += 1
    assert lines[end] == '}', (m.group(1), lines[end])
    body = lines[j + 2:end]
    used = sorted({(mm.group(1), mm.group(2)) for l in body for mm in slot_re.finditer(l)},
                  key=lambda t: (t[0], int(t[1])))
    new_body = []
    prog = re.match(r'(P\d+)C', m.group(1)).group(1)
    for l in body:
        mc = case_re.match(l)
        if prune and mc and int(mc.group(1)) not in targets[prog]:
            stats['pruned'] = stats.get('pruned', 0) + 1
            continue
        if not slot_re.search(l):
            new_body.append(l)
            continue
        mi = issue_re.match(l)
        if mi:
            ind, fn, u, kind, k, flag = mi.groups()
            new_body.append(f'{ind}{local(kind, k)} = vu1aot::{fn}v<{u}>(c, c.{kind}[{k}]{flag or ""});')
            stats['issues'] += 1
            continue
        ml = lowvf_re.match(l)
        if ml:
            ind, k = ml.groups()
            new_body.append(f'{ind}V{k} = _mm_load_ps(lo.vf); _mm_store_ps(c.vfv[{k}], V{k});')
            stats['lower'] += 1
            continue
        mb = blend_re.match(l)
        if mb:
            ind, reg, kind, k, lanes = mb.groups()
            new_body.append(f'{ind}vu1aot::blendV(c.st->{reg}, {local(kind, k)}, {lanes});')
            stats['commits'] += 1
            continue
        raise SystemExit(f'unhandled slot use in {m.group(1)}: {l}')
    out.append(lines[i])
    out.append('{')
    out.append('  uint64_t cyc = c.cycle;')
    for kind, k in used:
        out.append(f'  __m128 {local(kind, k)} = _mm_load_ps(c.{kind}[{k}]);')
    out.extend(new_body)
    out.append('}')
    stats['chunks'] += 1
    i = end + 1

open(dst, 'w', encoding='utf-8', newline='\n').write('\n'.join(out))
print('regs: chunks', stats['chunks'], 'issues', stats['issues'], 'lower results', stats['lower'],
      'commits', stats['commits'], 'switch cases pruned', stats.get('pruned', 0))
