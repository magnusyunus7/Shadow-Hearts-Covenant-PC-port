# find_thunks.py <out_FIELD dir> : lists C++ "this" adjustor thunks (j <func> with addiu $a0, $a0, imm
# in the delay slot) in PS2Recomp output that have no entry (not a function start, no "case" label).
# A thunk right after a nop or a delay slot can only be reached by a call through a vtable, so a
# missing entry freezes the game when it is called ([guest-branch:missing-target]).
import re
import sys
from pathlib import Path

d = Path(sys.argv[1])
ins_re = re.compile(r'^\s*// 0x([0-9a-f]+): 0x([0-9a-f]+)\s+(.*)$')
entries = set()
thunks = []
for f in sorted(d.glob('sub_*.cpp')):
    text = f.read_text(errors='replace')
    entries.add(int(re.match(r'sub_([0-9A-F]{8})', f.name).group(1), 16))
    entries.update(int(c, 16) for c in re.findall(r'case 0x([0-9a-f]+)u:', text))
    ins = [(int(a, 16), int(w, 16), t) for a, w, t in
           (m.groups() for m in map(ins_re.match, text.splitlines()) if m)]
    for i in range(1, len(ins) - 1):
        addr, word, txt = ins[i]
        if (word >> 26) == 2 and 'addiu       $a0, $a0' in ins[i + 1][2]:
            prev_word, prev_txt = ins[i - 1][1], ins[i - 1][2]
            vtable_only = prev_word == 0 or 'Delay Slot' in prev_txt
            thunks.append((addr, txt.strip(), vtable_only, f.name))
missing = [t for t in thunks if t[0] not in entries]
print(f'{len(thunks)} thunks, {len(missing)} without an entry')
for addr, txt, vtable_only, name in sorted(missing):
    print(f'0x{addr:x} {txt} {"vtable-only" if vtable_only else "reached by fall-through"} {name}')
