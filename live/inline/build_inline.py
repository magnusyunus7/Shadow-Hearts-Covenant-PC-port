# Builds ps2EntryRunner.vulkan-inline.exe: the hotstatic build with the 877 stock unity objects of the
# recompiled game code from this folder's obj\ (compiled by compile.cmd from gen.py's compile.rsp:
# claude-nolog's flags plus /FI inline.h; the 30 largest keep claude-nolog's, see resume.py), and
# writes run-inline-test.cmd on top of run-hotstatic-test.cmd. This is compiled in: run-hotstatic-test.cmd is the same build without it.
# Run from build_inline.cmd after compile.cmd has finished.
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
# compile.cmd ran out of compiler memory on the largest units and was resumed by resume.py +
# compile-rest.cmd; units listed in nolog-units.txt keep claude-nolog's object (see resume.py).
done = (here / 'compile-rest.done').read_text().split()
assert done == ['exit', '0'], done
keep_nolog = {int(x) for x in (here / 'nolog-units.txt').read_text().split()}
fresh = __import__('datetime').datetime(2026, 12, 10, 8, 43, 40).timestamp()  # compile.cmd's second start

rsp = (work / 'claude-hotstatic' / 'hotstatic-link.rsp').read_text()
# Only the stock units (claude-nolog\obj) are swapped; the 52 units earlier fixes rebuilt from their
# own patched sources stay exactly as linked.
n = kept = 0
def swap(m):
    global n, kept
    if '\\claude-nolog\\obj\\' not in m.group(1).lower():
        kept += 1
        return m.group(0)
    if int(m.group(2)) in keep_nolog:
        kept += 1
        return m.group(0)
    n += 1
    new = here / 'obj' / f'unity_{int(m.group(2))}_cxx.obj'
    assert new.exists() and new.stat().st_size > 0 and new.stat().st_mtime > fresh, new  # from the narrowed inline.h
    return '"' + str(new) + '"'
rsp = re.sub(r'"([^"]*unity_(\d+)_cxx\.obj)"', swap, rsp, flags=re.I)
assert n == 877 - len(keep_nolog) and kept == 52 + len(keep_nolog), (n, kept)
print('swapped', n, 'stock units; kept', len(keep_nolog), 'large stock units and 52 patched units')
assert rsp.count('vu-gs-hotstatic.pgd') == 1
shutil.copyfile(game / 'vu-gs-hotstatic.pgd', game / 'vu-gs-inline.pgd')
rsp = rsp.replace('vu-gs-hotstatic.pgd', 'vu-gs-inline.pgd')
assert rsp.count('ps2EntryRunner.vulkan-hotstatic.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-hotstatic.', 'ps2EntryRunner.vulkan-inline.')
out = here / 'inline-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-inline.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-inline.exe')

base = (game / 'run-hotstatic-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-hotstatic.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-inline.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Inlined game-code helpers (claude-inline): run-hotstatic-test.cmd, but the recompiled game code has',
          'rem   its register helpers (Ps2SetGprLow64, Ps2ExtractEpi64/32) inlined',
          'rem   instead of called. Same results. Compiled in: run-hotstatic-test.cmd is the same build without it.',
          'rem Everything below is run-hotstatic-test.cmd.']
(game / 'run-inline-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-inline-test.cmd')
