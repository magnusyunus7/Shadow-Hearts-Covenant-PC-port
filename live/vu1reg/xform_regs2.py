# xform_regs2.py <in.cpp> <out.cpp>: results committed in the same node as their issue are blended
# from a block-local value instead of being reloaded from their staging slot.
#
# The issue still writes the slot (write-through). A rewrite needs the commit (blend from the same
# slot) later in the same block, at the same brace depth, with no other line mentioning that slot in
# between, so the local holds exactly what the slot holds at the commit.
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
lines = open(src, encoding='utf-8').read().split('\n')

issue_re = re.compile(r'^(\s*)vu1aot::(fmacL|fmacI|plainV)<(0x[0-9A-F]+u)>\(c, c\.(vfv|accv)\[(\d+)\](, -?\d+)?\);$')
lowvf_re = re.compile(r'^(\s*)_mm_store_ps\(c\.vfv\[(\d+)\], _mm_load_ps\(lo\.vf\)\);$')
blend_re = re.compile(r'^(\s*)vu1aot::blend\(c\.st->(vf\[\d+\]|acc), c\.(vfv|accv)\[(\d+)\], (\d+)\);$')

done = {}
count = dict(fmac=0, lower=0, kept=0)
for i, l in enumerate(lines):
    mi = issue_re.match(l)
    ml = None if mi else lowvf_re.match(l)
    if not (mi or ml):
        continue
    if mi:
        kind, k = mi.group(4), mi.group(5)
    else:
        kind, k = 'vfv', ml.group(2)
    slot = f'c.{kind}[{k}]'
    depth = 0
    commit = None
    for j in range(i + 1, min(i + 60, len(lines))):
        t = lines[j]
        mb = blend_re.match(t)
        if mb and f'c.{mb.group(3)}[{mb.group(4)}]' == slot:
            if depth == 0:
                commit = j
            break
        if slot in t:
            break
        if 'goto ' in t or 'return' in t or t.startswith('N'):
            break
        depth += t.count('{') - t.count('}')
        if depth < 0:
            break
    if commit is None:
        count['kept'] += 1
        continue
    name = f'r{i}'
    if mi:
        ind, fn, u, _, _, flag = mi.groups()
        lines[i] = f'{ind}const __m128 {name} = vu1aot::{fn}v<{u}>(c, {slot}{flag or ""});'
        count['fmac'] += 1
    else:
        ind = ml.group(1)
        lines[i] = f'{ind}const __m128 {name} = _mm_load_ps(lo.vf); _mm_store_ps({slot}, {name});'
        count['lower'] += 1
    mb = blend_re.match(lines[commit])
    lines[commit] = f'{mb.group(1)}vu1aot::blendV(c.st->{mb.group(2)}, {name}, {mb.group(5)});'

open(dst, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
print('regs2: same-node commits from a local:', count['fmac'], 'fmac/plain,', count['lower'], 'lower;',
      count['kept'], 'left as they were')
