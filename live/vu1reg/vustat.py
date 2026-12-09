# vustat.py <log>...: VU1 microcode us per translated run and mtvu busy, per 10 s line (skipping the first 3).
import re, sys
for p in sys.argv[1:]:
    us, busy, fr = [], [], []
    for l in open(p, errors='replace'):
        m = re.search(r'\[vu1\] 10.0s: microcode (\d+)ms; translated runs=(\d+)', l)
        if m and int(m.group(2)) > 1000: us.append(int(m.group(1)) * 1000 / int(m.group(2)))
        m = re.search(r'\[mtvu\] 10.\ds worker busy (\d+)%', l)
        if m: busy.append(int(m.group(1)))
        m = re.search(r'guest_vblank_per_s=([\d.]+)', l)
        if m: fr.append(float(m.group(1)))
    us = us[3:]; busy = busy[3:]
    f = lambda a: sum(a) / len(a) if a else float('nan')
    print(f'{p.split("/")[-1]:24s} vu1 us/run {f(us):6.2f} (n={len(us)})  mtvu busy {f(busy):5.1f}%  vblank/s {f(fr[10:]):5.1f}  battle={"yes" if "battle-ready signal held" in open(p, errors="replace").read() else "no"}')
