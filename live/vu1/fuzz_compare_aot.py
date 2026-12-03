"""Run fuzzbase.exe and fuzzfast.exe over many seeds and compare every case.
usage: python -I fuzz_compare.py <first_seed> <seeds> <cases> [NAME=VALUE ...]"""
import os
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
fast = str(here.parent / 'claude-vufast' / 'fuzzfast.exe')
first, seeds, cases = (int(a) for a in sys.argv[1:4])
env = dict(os.environ)
for item in sys.argv[4:]:
    k, v = item.split('=', 1)
    env[k] = v


def run(exe, seed):
    r = subprocess.run([exe if Path(exe).is_absolute() else here / exe, str(seed), str(cases)], capture_output=True, text=True, env=env, timeout=900)
    lines = [l for l in r.stdout.splitlines() if l and l[0].isdigit()]
    return lines, r.stderr


total_diff = 0
total_resumes = 0
reserved = 0
for seed in range(first, first + seeds):
    a, ea = run(fast, seed)
    b, eb = run('fuzzaot.exe', seed)
    assert len(a) == cases and len(b) == cases, (seed, len(a), len(b))
    diffs = [x.split()[0] for x, y in zip(a, b) if x != y]
    total_diff += len(diffs)
    reserved += ea.count('reserved')
    total_resumes += int(ea.rsplit('resumes=', 1)[1].split()[0])
    if diffs:
        print(f'seed {seed}: {len(diffs)} differing cases: {diffs[:10]}')
print(f'seeds={seeds} cases={seeds * cases} resumes={total_resumes} reserved-stops={reserved} differing={total_diff}')
sys.exit(1 if total_diff else 0)
