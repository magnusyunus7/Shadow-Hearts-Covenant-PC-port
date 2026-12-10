# resume.py: writes compile-rest.rsp (/MP4) with the stock units that still lack a good object from
# this compile (empty, truncated, or older than the narrowed inline.h), leaving out the very large
# units, and compile-big.rsp (/MP1) with the large units that are compiled anyway (BIG_KEEP).
# The other large units (claude-nolog object over 1 MB: the overlay banks with the biggest generated
# functions) keep claude-nolog's object: forcing the helpers inline there needs over 3 GB of compiler
# heap per unit, more than this 7.4 GB machine can run in parallel. That is exact either way: the
# helpers are static, one copy per unit. build_inline.py takes the claude-nolog object for those.
import datetime, re, struct
from pathlib import Path
here = Path(__file__).resolve().parent
nolog = here.parent / 'claude-nolog' / 'obj'
BIG = 1000000
BIG_KEEP = {618}  # unity_618: the battle overlay's hot sub_004A3130
cut = datetime.datetime(2026, 12, 10, 8, 43, 40).timestamp()
def ok(p):
    if not p.exists() or p.stat().st_mtime < cut: return False
    b = p.read_bytes()
    if len(b) < 56: return False
    nsec, symptr, nsym = struct.unpack_from('<III', b, 44)
    st = symptr + nsym * 20
    return st + 4 <= len(b) and st + struct.unpack_from('<I', b, st)[0] == len(b)
lines = (here / 'compile.rsp').read_text().split('\n')
base, units = lines[0], [l for l in lines[1:] if l.strip()]
rest, big, skipped = [], [], []
for u in units:
    n = int(re.search(r'unity_(\d+)_cxx', u).group(1))
    if ok(here / 'obj' / f'unity_{n}_cxx.obj'):
        continue
    if (nolog / f'unity_{n}_cxx.obj').stat().st_size > BIG:
        (big if n in BIG_KEEP else skipped).append((n, u))
    else:
        rest.append(u)
assert ' /MP4' in base
(here / 'compile-rest.rsp').write_text('\n'.join([base] + rest) + '\n', encoding='ascii')
(here / 'compile-big.rsp').write_text('\n'.join([base.replace(' /MP4', ' /MP1')] + [u for _, u in big]) + '\n', encoding='ascii')
(here / 'nolog-units.txt').write_text(' '.join(str(n) for n, _ in skipped) + '\n')
print('rest', len(rest), 'big', [n for n, _ in big], 'kept from claude-nolog', len(skipped))
