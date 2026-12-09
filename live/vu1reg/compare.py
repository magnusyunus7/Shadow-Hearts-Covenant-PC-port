"""Compare two replay builds: unit tests must match, and every capture must give
identical records/matched/packets/cycles/GIF checksum/machine-state hash.
Timing is the median of interleaved runs.

usage: python -I compare.py base.exe candidate.exe [rounds] [env NAME=VALUE ...]
"""
import os
import subprocess
import sys
from pathlib import Path
from statistics import median

here = Path(__file__).resolve().parent
work = here.parent
cwd = work.parent
base, cand = (here / a for a in sys.argv[1:3])
rounds = sys.argv[3] if len(sys.argv) > 3 else '120'
env = dict(os.environ)
for item in sys.argv[4:]:
    key, value = item.split('=', 1)
    env[key] = value

fixtures = [work / 'vulkan-prototype/game/domremy-vu1.bin',
            Path('C:/shc/research/vu1-sky-pan.bin'),
            Path('C:/shc/research/vu1-collapse.bin'),
            work / 'vulkan-prototype/game/battle-vu1.bin',
            here / 'p16-battle.bin']
if os.environ.get('CMP_ONLY'):
    fixtures = [f for f in fixtures if os.environ['CMP_ONLY'] in f.name]


def tests(exe):
    r = subprocess.run([exe], cwd=cwd, capture_output=True, text=True, timeout=120, env=env)
    lines = [l.strip() for l in r.stdout.splitlines()
             if '[Run]' in l or '[Failed]' in l or l.startswith(('Passed:', 'Failed:'))]
    return r.returncode, lines


tb, tc = tests(base), tests(cand)
print('tests base:', tb[1][-2:], ' candidate:', tc[1][-2:])
assert tb == tc, 'unit test results differ'

ok = True
for fixture in fixtures:
    invariants = {}
    times = {0: [], 1: []}
    for order in ((0, 1), (1, 0), (0, 1), (1, 0), (0, 1)):
        for v in order:
            exe = (base, cand)[v]
            r = subprocess.run([exe, fixture, rounds], cwd=cwd, capture_output=True, text=True,
                               check=True, timeout=600, env=env)
            inv, elapsed = r.stdout.splitlines()[-1].rsplit(' seconds=', 1)
            invariants.setdefault(v, inv)
            if invariants[v] != inv:
                print('  non-deterministic', v, inv)
                ok = False
            times[v].append(float(elapsed))
    same = invariants[0] == invariants[1]
    ok &= same
    b, c = median(times[0]), median(times[1])
    print(f'{fixture.name}: {"IDENTICAL" if same else "DIFFERENT"}  {b:.3f}s -> {c:.3f}s  ({b / c:.2f}x)')
    if not same:
        print('  base     ', invariants[0])
        print('  candidate', invariants[1])
print('ALL IDENTICAL' if ok else 'MISMATCH')
sys.exit(0 if ok else 1)
