"""fuzz_cmp.py <first_seed> <seeds> <cases>: interpreter vs old vs new translation, case by case."""
import os, subprocess, sys
from pathlib import Path
here = Path(__file__).resolve().parent
first, seeds, cases = (int(a) for a in sys.argv[1:4])


def run(exe, seed, **extra):
    env = dict(os.environ, FUZZ_OPXYZ='1', **extra)
    r = subprocess.run([str(here / exe), str(seed), str(cases)], capture_output=True, text=True, env=env, timeout=900)
    return [l for l in r.stdout.splitlines() if l and l[0].isdigit()], r.stderr


bad = {'interp-vs-old': 0, 'interp-vs-new': 0, 'old-vs-new': 0}
for seed in range(first, first + seeds):
    i, _ = run('fuzzold.exe', seed, PS2X_VU1_AOT='0')
    o, _ = run('fuzzold.exe', seed)
    n, en = run('fuzznew.exe', seed)
    assert len(i) == len(o) == len(n) == cases, (seed, len(i), len(o), len(n))
    for key, a, b in (('interp-vs-old', i, o), ('interp-vs-new', i, n), ('old-vs-new', o, n)):
        d = [x.split()[0] for x, y in zip(a, b) if x != y]
        bad[key] += len(d)
        if d and key != 'interp-vs-old':
            print(f'seed {seed} {key}: {len(d)} differing: {d[:8]}')
print(f'seeds={seeds} cases={seeds * cases}', ' '.join(f'{k}={v}' for k, v in bad.items()))
sys.exit(1 if bad['old-vs-new'] or bad['interp-vs-new'] > bad['interp-vs-old'] else 0)
