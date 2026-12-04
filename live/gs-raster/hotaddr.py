"""hotaddr.py prof map N [substr]: top leaf addresses (all threads) with function names; substr filters names."""
import sys, re, bisect
from collections import Counter
prof, mp = sys.argv[1], sys.argv[2]; N = int(sys.argv[3]); sub = sys.argv[4] if len(sys.argv) > 4 else ''
base = 0x140000000
addrs, names = [], []
pub = False
sym = re.compile(r'^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s')
for line in open(mp, errors='replace'):
    if 'Publics by Value' in line: pub = True; continue
    if pub:
        m = sym.match(line)
        if m: addrs.append(int(m.group(2), 16)); names.append(m.group(1))
o = sorted(range(len(addrs)), key=addrs.__getitem__); addrs = [addrs[i] for i in o]; names = [names[i] for i in o]
c = Counter(); fn = Counter(); tot = 0
for line in open(prof):
    if line.startswith('#') or line.startswith('=='): continue
    p = line.split()
    if len(p) < 2: continue
    n = int(p[0]); leaf = p[1]; tot += n
    if not leaf.startswith('exe+'): continue
    a = base + int(leaf[4:], 16); i = bisect.bisect_right(addrs, a) - 1
    nm = names[i]
    if sub and sub not in nm: continue
    c[a] += n; fn[(addrs[i], nm)] += n
print('total samples', tot)
for (a, nm), n in fn.most_common(8): print(f'{n:6d} {a:x} {nm[:150]}')
for a, n in c.most_common(N): print(f'{n:6d} {a:x}')
