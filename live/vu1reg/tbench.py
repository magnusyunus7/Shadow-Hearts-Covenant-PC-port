"""tbench.py <fixture> <rounds> <reps> exe...: alternating timed runs; min and median seconds."""
import subprocess, sys
from pathlib import Path
from statistics import median
here = Path(__file__).resolve().parent
fixture, rounds, reps = sys.argv[1], sys.argv[2], int(sys.argv[3])
exes = sys.argv[4:]
t = {e: [] for e in exes}
inv = {}
for r in range(reps):
    for e in (exes if r % 2 == 0 else exes[::-1]):
        out = subprocess.run([str(here / e), fixture, rounds], cwd=here.parent.parent, capture_output=True,
                             text=True, check=True).stdout.splitlines()[-1]
        a, b = out.rsplit(' seconds=', 1)
        inv.setdefault(e, a)
        t[e].append(float(b))
base = exes[0]
for e in exes:
    same = 'same' if inv[e] == inv[base] else 'DIFFERENT'
    print(f'{e:14s} min {min(t[e]):.3f} med {median(t[e]):.3f}  x{min(t[base]) / min(t[e]):.3f} (min) x{median(t[base]) / median(t[e]):.3f} (med)  {same}')
