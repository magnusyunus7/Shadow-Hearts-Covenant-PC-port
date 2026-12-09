# symprof.py <map> <prof> [n]: self samples per function from sampler.exe output.
import bisect, re, sys, collections
mapf, proff = sys.argv[1:3]; N = int(sys.argv[3]) if len(sys.argv) > 3 else 40
base = 0x140000000; syms = []
for line in open(mapf, errors='replace'):
    m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', line)
    if m: syms.append((int(m.group(2), 16) - base, m.group(1)))
    elif 'Preferred load address is' in line: base = int(line.split()[-1], 16)
syms.sort(); addrs = [a for a, _ in syms]
c = collections.Counter(); tot = 0
for line in open(proff):
    if line.startswith('#'): continue
    n, rip = line.split(); n = int(n); rip = int(rip, 16); tot += n
    i = bisect.bisect_right(addrs, rip) - 1
    c[syms[i][1] if i >= 0 else '?'] += n
print('samples', tot)
groups = collections.Counter()
for k, v in c.items():
    g = 'vu1 program chunks' if re.match(r'\?P\d+C\d+@', k) else ('vu1 program dispatch' if re.match(r'\?P\d+@', k) else
        ('vu1aot helpers' if 'vu1aot' in k else 'other'))
    groups[g] += v
for g, v in groups.most_common(): print(f'{100*v/tot:5.1f} {g}')
for k, v in c.most_common(N): print(f'{100*v/tot:5.1f} {k[:110]}')
