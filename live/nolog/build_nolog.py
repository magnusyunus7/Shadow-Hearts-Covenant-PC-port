# Builds ps2EntryRunner.vulkan-nolog2.exe: the present build with the recompiled game code's unity
# objects rebuilt without the per-function trace checks (nolog.h; compile.rsp from gen.py, compiled
# by build_nolog.cmd), and writes run-nolog2-test.cmd on top of run-present-test.cmd.
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-present' / 'present-link.rsp').read_text()
# Only the stock units (field-test-objects) are swapped. The 52 units that earlier fixes rebuilt from
# their own patched sources (thunk-entry, lantern/main entries, battle-assist, shatter, gy-seam, ...)
# stay exactly as linked: rebuilding them from the stock unity sources drops those fixes (nolog's
# first build lost the lantern entry 0x514320 and froze there).
n = kept = 0
def swap(m):
    global n, kept
    if 'field-test-objects' not in m.group(1).lower():
        kept += 1
        return m.group(0)
    n += 1
    return '"' + str(here / 'obj' / f'unity_{int(m.group(2))}_cxx.obj') + '"'
rsp = re.sub(r'"([^"]*unity_(\d+)_cxx\.obj)"', swap, rsp, flags=re.I)
assert n + kept == 929 and kept == 52, (n, kept)
print('swapped', n, 'stock units, kept', kept, 'patched units')
for i in range(929):
    assert (here / 'obj' / f'unity_{i}_cxx.obj').exists(), i
assert rsp.count('vu-gs-present.pgd') == 1
shutil.copyfile(game / 'vu-gs-present.pgd', game / 'vu-gs-nolog2.pgd')
rsp = rsp.replace('vu-gs-present.pgd', 'vu-gs-nolog2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-present.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-present.', 'ps2EntryRunner.vulkan-nolog2.')
out = here / 'nolog-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-nolog.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-nolog2.exe')

base = (game / 'run-present-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-present.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-nolog2.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Lighter game code (claude-nolog, second build): run-present-test.cmd, but the recompiled game functions no',
    'rem   longer check the per-call trace switch (PS2X_FNTRACE) on entry and exit. This is compiled in:',
    'rem   run-present-test.cmd is the same build with the checks.',
    'rem Everything below is run-present-test.cmd.',
]
(game / 'run-nolog2-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-nolog2-test.cmd')
