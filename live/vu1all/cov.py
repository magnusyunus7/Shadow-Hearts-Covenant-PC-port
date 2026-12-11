# cov.py <in.cpp> <out.cpp>: test-only copy that counts which translated blocks ran (g_cov), with each program's block range.
import re, sys
t = open(sys.argv[1]).read(); n = 0; ranges = []; out = []; cur = None
for l in t.split('\n'):
    m = re.match(r'static int (P\d+)C\d+\(', l)
    if m and m.group(1) != cur:
        cur = m.group(1); ranges.append([cur, n])
    out.append(l)
    if re.match(r'N\d+: // pc ', l): out[-1] = l.replace(': //', f': g_cov[{n}] = 1; //', 1); n += 1
t = '\n'.join(out).replace('namespace\n{\n', f'extern unsigned char g_cov[]; unsigned char g_cov[{n + 1}];\nnamespace\n{{\n', 1)
ends = [r[1] for r in ranges[1:]] + [n]
t += f'\nextern const int g_covN, g_covStart[], g_covEnd[]; const int g_covN = {len(ranges)};\nconst int g_covStart[] = {{' + ','.join(str(r[1]) for r in ranges) + '};\nconst int g_covEnd[] = {' + ','.join(map(str, ends)) + '};\n'
open(sys.argv[2], 'w').write(t); print(len(ranges), 'programs', n, 'blocks')
