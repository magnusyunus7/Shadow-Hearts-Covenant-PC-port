"""Summarize a ps2x host profile (PS2X_PROFILE) per thread, with names from the linker map.
usage: python -I prof_report.py <profile.prof> <exe.map> [top=25] [first_interval] [last_interval]

Each profile line is "<count> <leaf> | <caller stack...>" inside "== interval N thread=T" blocks.
'self' counts the leaf function; 'total' counts every function on the stack once per sample.
"""
import bisect
import re
import subprocess
import sys
from collections import Counter, defaultdict

prof_path, map_path = sys.argv[1], sys.argv[2]
# A folder of maps (build_vuaot.py saves mapsuaot-YYYYmmdd-HHMMSS.map): use the newest build
# that is older than the profile, i.e. the exe that wrote it.
import os, time
if os.path.isdir(map_path):
    pstamp = time.strftime('%Y%m%d-%H%M%S', time.localtime(os.path.getmtime(prof_path)))
    cands = sorted(f for f in os.listdir(map_path) if f.endswith('.map') and f.split('-', 1)[-1][:-4] <= pstamp)
    if not cands:
        sys.exit('no map older than the profile in ' + map_path)
    map_path = os.path.join(map_path, cands[-1])
    print('using map', map_path)
top = int(sys.argv[3]) if len(sys.argv) > 3 else 25
first = int(sys.argv[4]) if len(sys.argv) > 4 else 0
last = int(sys.argv[5]) if len(sys.argv) > 5 else 1 << 30

base = 0x140000000
addrs, names = [], []
in_publics = False
sym_re = re.compile(r'^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s')
with open(map_path, errors='replace') as f:
    for line in f:
        if 'Publics by Value' in line:
            in_publics = True
            continue
        if in_publics:
            if line.startswith(' Static symbols'):
                continue
            m = sym_re.match(line)
            if m:
                addrs.append(int(m.group(2), 16))
                names.append(m.group(1))
order = sorted(range(len(addrs)), key=addrs.__getitem__)
addrs = [addrs[i] for i in order]
names = [names[i] for i in order]


def name_of(frame):
    if not frame.startswith('exe+'):
        return frame.split('+')[0]
    a = base + int(frame[4:], 16)
    i = bisect.bisect_right(addrs, a) - 1
    return names[i] if i >= 0 else frame


self_c = defaultdict(Counter)
total_c = defaultdict(Counter)
samples = Counter()
interval = 0
thread = None
with open(prof_path, errors='replace') as f:
    for line in f:
        line = line.strip()
        m = re.match(r'== interval (\d+) thread=(\S+)', line)
        if m:
            interval, thread = int(m.group(1)), m.group(2)
            continue
        if not line or line.startswith('#') or thread is None or not (first <= interval <= last):
            continue
        head, _, stack = line.partition('|')
        parts = head.split()
        if len(parts) < 2:
            continue
        count = int(parts[0])
        leaf = name_of(parts[1])
        samples[thread] += count
        self_c[thread][leaf] += count
        seen = {leaf}
        for fr in stack.split():
            seen.add(name_of(fr))
        for n in seen:
            total_c[thread][n] += count

# Demangle the names that will be printed.
wanted = set()
for t in samples:
    wanted.update(n for n, _ in self_c[t].most_common(top))
    wanted.update(n for n, _ in total_c[t].most_common(top))
mangled = sorted(n for n in wanted if n.startswith('?'))
pretty = {}
if mangled:
    try:
        out = subprocess.run(['undname'] + mangled, capture_output=True, text=True).stdout
        for n, d in re.findall(r'Undecoration of :- "(.*?)"\s*is :- "(.*?)"', out, re.S):
            pretty[n] = d
    except OSError:
        pass


def show(n):
    s = pretty.get(n, n)
    return s if len(s) <= 110 else s[:107] + '...'


for t in sorted(samples, key=lambda t: -samples[t]):
    n = samples[t]
    print(f'=== thread {t}: {n} samples')
    print('  self:')
    for name, c in self_c[t].most_common(top):
        print(f'    {100.0 * c / n:5.1f}%  {show(name)}')
    print('  total (on stack):')
    for name, c in total_c[t].most_common(top):
        print(f'    {100.0 * c / n:5.1f}%  {show(name)}')
