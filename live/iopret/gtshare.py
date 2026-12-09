# gtshare.py <map> <prof> [first interval]: game-thread busy and the share of its samples in a few
# IOP functions (anywhere in the 6-deep stack), over intervals >= first (default 7).
import re, sys, bisect, collections
mapf, proff = sys.argv[1], sys.argv[2]
first = int(sys.argv[3]) if len(sys.argv) > 3 else 7
syms = []
for line in open(mapf, encoding='utf-8', errors='replace'):
    m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', line)
    if m:
        syms.append((int(m.group(2), 16) - 0x140000000, m.group(1)))
syms.sort()
addrs = [a for a, _ in syms]
def name(tok):
    if not tok.startswith('exe+'):
        return tok.split('+')[0]
    a = int(tok[4:], 16)
    i = bisect.bisect_right(addrs, a) - 1
    return syms[i][1] if i >= 0 else tok
keys = {'IOP runEeCycles': 'runEeCycles@IopEmulator', 'fastBatch': 'fastBatch@Impl', 'step': '?step@Impl@IopEmulator',
        'dispatchImport': 'dispatchImport@Impl', 'SPU2 render': 'render@Spu2'}
tot = busy = 0
inc = collections.Counter()
cur = None
cache = {}
for line in open(proff, encoding='utf-8', errors='replace'):
    if line.startswith('== interval'):
        m = re.match(r'== interval (\d+) thread=(\w+) samples=(\d+)', line)
        cur = (int(m.group(1)), m.group(2))
        if cur[0] >= first and cur[1] == 'game':
            tot += int(m.group(3))
        continue
    if not cur or cur[0] < first or cur[1] != 'game' or '|' not in line:
        continue
    n, rest = line.split(None, 1)
    n = int(n)
    top, stack = rest.split('|', 1)
    if not top.strip().startswith(('ntdll', 'KERNELBASE', 'win32u')):
        busy += n
    names = set()
    for t in [top.strip()] + stack.split():
        if t not in cache:
            cache[t] = name(t)
        names.add(cache[t])
    for k, pat in keys.items():
        if any(pat in s for s in names):
            inc[k] += n
print(f'{proff}: game samples {tot}, busy {100*busy/max(tot,1):.1f}%  ' +
      '  '.join(f'{k} {100*inc[k]/max(tot,1):.1f}%' for k in keys))
