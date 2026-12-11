# logwait.py <map> <prof>: seconds each thread spent blocked or busy inside log writes
import re, sys, bisect, collections
M, P = sys.argv[1:3]; syms = []
for line in open(M, errors='replace'):
    m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', line)
    if m: syms.append((int(m[2], 16) - 0x140000000, m[1]))
syms.sort(); ad = [a for a, _ in syms]; cache = {}
def nm(t):
    if t not in cache:
        cache[t] = syms[bisect.bisect_right(ad, int(t[4:], 16)) - 1][1] if t.startswith('exe+') else t
    return cache[t]
th = None; tot = collections.Counter(); log = collections.Counter(); ivs = set(); per = collections.Counter()
for line in open(P, errors='replace'):
    if line.startswith('== interval'): p = line.split(); ivs.add(p[2]); iv = p[2]; th = p[3].split('=')[1]; continue
    if th is None or '|' not in line or line[0] == '#': continue
    a, _, st = line.partition('|'); n, leaf = a.split(None, 1); n = int(n); tot[th] += n
    fr = [nm(x) for x in [leaf.strip()] + st.split()]
    if any(x == 'fprintf' or 'printf' in x or x.startswith('??$endl@') or x.startswith('??$?6U?$char_traits') for x in fr): log[th] += n; per[th, iv] += n
for t in ('game', 'main', 'gs', 'mtvu'):
    s = 10 * len(ivs) / tot[t] if tot[t] else 0
    print('%-5s %.2f s of %d s in log writes; worst 10 s: %.2f s' % (t, log[t] * s, 10 * len(ivs), max([v for (x, _), v in per.items() if x == t] or [0]) * s))
