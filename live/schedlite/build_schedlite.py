# Builds ps2EntryRunner.vulkan-schedlite.exe: the spu2batch build with this folder's EeScheduler.obj
# (patch_schedlite.py on claude-steady's EeScheduler.cpp, compiled with steady's scheduler compile line;
# PS2X_SCHED_LITE=0 = spu2batch), and writes run-schedlite-test.cmd on top of run-spu2batch-test.cmd.
# Run from build_schedlite.cmd.
from pathlib import Path
import re
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run([sys.executable, '-I', str(here / 'patch_schedlite.py')], check=True)
flags = (work / 'claude-steady' / 'scheduler-compile.rsp').read_text().split('\n')[0]
obj = here / 'EeScheduler.obj'
flags, k = re.subn(r'/Fo"[^"]*"', lambda _: '/Fo"' + str(obj) + '"', flags)
assert k == 1
flags, k = re.subn(r'/Fd"[^"]*"', lambda _: '/Fd"' + str(here / 'scheduler.pdb') + '"', flags)
assert k == 1
rsp_c = here / 'scheduler-compile.rsp'
rsp_c.write_text(flags + '\n"' + str(here / 'EeScheduler.cpp') + '"\n', encoding='ascii')
subprocess.run(['cl', f'@{rsp_c}'], check=True, cwd=here)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-spu2batch' / 'spu2batch-link.rsp').read_text()
old = '"' + str(work / 'claude-steady' / 'EeScheduler.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-spu2batch.pgd') == 1
shutil.copyfile(game / 'vu-gs-spu2batch.pgd', game / 'vu-gs-schedlite.pgd')
rsp = rsp.replace('vu-gs-spu2batch.pgd', 'vu-gs-schedlite.pgd')
assert rsp.count('ps2EntryRunner.vulkan-spu2batch.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-spu2batch.', 'ps2EntryRunner.vulkan-schedlite.')
out = here / 'schedlite-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-schedlite.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-schedlite.exe')

base = (game / 'run-spu2batch-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2batch.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-schedlite.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter EE scheduler (claude-schedlite): run-spu2batch-test.cmd, but scheduler passes skip the',
          'rem   event lock, host clock and list scan when no deadline is due or event posted, and due',
          'rem   deadlines are gathered without a heap allocation. Same events in the same order.',
          'rem   --sched-old = the old paths, --sched-check = each skip verified under the lock.',
          'set "PS2X_SCHED_LITE="',
          'for %%a in (%*) do if /i "%%~a"=="--sched-old" set "PS2X_SCHED_LITE=0"',
          'for %%a in (%*) do if /i "%%~a"=="--sched-check" set "PS2X_SCHED_LITE=2"',
          'rem Everything below is run-spu2batch-test.cmd.']
(game / 'run-schedlite-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-schedlite-test.cmd')
