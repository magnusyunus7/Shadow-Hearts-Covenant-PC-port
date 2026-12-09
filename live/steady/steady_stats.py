# steady_stats.py <log>...: battle-only (after the battle-ready marker) means of the per-5 s lines.
import re, sys
N = int(sys.argv[1]); paths = sys.argv[2:]
for path in paths:
    lines = open(path, errors='replace').read().splitlines()
    start = next((i for i, l in enumerate(lines) if 'battle-ready signal held' in l), None)
    if start is None:
        print(path, 'no battle'); continue
    acc = {}
    def add(key, val):
        acc.setdefault(key, []).append(val)
    seen = 0
    for l in lines[start:]:
        if 'frame:rate' in l:
            seen += 1
            if seen > N: break
        m = re.search(r'uploads_per_s=([\d.]+) guest_vblank_per_s=([\d.]+)', l)
        if m: add('uploads/s', float(m.group(1))); add('vblank/s', float(m.group(2)))
        for tag in ('frame:steady', 'flip:src'):
            if l.startswith('[' + tag + ']'):
                m = re.search(r'flips (\d+), vblanks per flip ([\d/]+), speed jerk ([\d.]+), host jitter ([\d.]+)', l)
                add(tag + ' flips/s', int(m.group(1)) / 5); add(tag + ' jerk', float(m.group(3))); add(tag + ' jitter', float(m.group(4)))
                h = [int(x) for x in m.group(2).split('/')]
                acc.setdefault(tag + ' hist', [0] * 6)
                acc[tag + ' hist'] = [a + b for a, b in zip(acc[tag + ' hist'], h)]
        m = re.search(r'\[frame:pace\] shown jitter ([\d.]+) ms, frames held (\d+)', l)
        if m: add('shown jitter', float(m.group(1))); add('held/5s', int(m.group(2)))
        m = re.search(r'\[vu1\] 10.0s: microcode (\d+)ms; translated runs=(\d+)', l)
        if m and int(m.group(2)): add('vu1 us/run', int(m.group(1)) * 1000 / int(m.group(2))); add('vu1 ms/s', int(m.group(1)) / 10)
        m = re.search(r'\[mtvu\] 10.0s worker busy (\d+)%', l)
        if m: add('mtvu busy %', int(m.group(1)))
        m = re.search(r'\[audio\] rate [\d.]+ tempo avg ([\d.]+)', l)
        if m: add('tempo', float(m.group(1)))
    out = []
    for k, v in acc.items():
        if k.endswith('hist'): out.append(f"{k} {'/'.join(map(str, v))}")
        else: out.append(f"{k} {sum(v) / len(v):.3f} (n={len(v)})")
    print('==', path.split('/')[-1]); print('  ' + '\n  '.join(out))
