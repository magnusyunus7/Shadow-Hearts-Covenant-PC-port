# busy.py <prof>: per 10 s interval, busy share (top sample not in an OS wait) of each thread kind
import collections, sys
st = collections.defaultdict(lambda: collections.defaultdict(lambda: [0, 0])); cur = None; ths = set()
for line in open(sys.argv[1], errors='replace'):
    if line.startswith('== interval'):
        p = line.split(); cur = (int(p[2]), p[3].split('=')[1]); ths.add(cur[1]); continue
    if cur is None or line.startswith('#') or '|' not in line:
        continue
    n, rest = line.split(' ', 1); top = rest.split('|', 1)[0].strip()
    s = st[cur[0]][cur[1]]; s[1] += int(n)
    if not top.startswith(('ntdll', 'KERNELBASE', 'kernel32', 'win32u')):
        s[0] += int(n)
ths = sorted(ths); print('iv ' + ' '.join(f'{t[:8]:>8}' for t in ths))
for iv in sorted(st):
    print(f'{iv:3d} ' + ' '.join(f'{100.0*st[iv][t][0]/st[iv][t][1]:8.0f}' if st[iv][t][1] else '       -' for t in ths))
