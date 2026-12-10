# Builds ps2EntryRunner.vulkan-vu1reset.exe: the iopcalls build with this folder's vu_core.obj
# (patch_vu1reset.py on claude-kickbulk's vu_core.cpp, same compile line; PS2X_VU1_LAZY_RESET=0 =
# iopcalls), and writes run-vu1reset-test.cmd on top of run-iopcalls-test.cmd. Run from build_vu1reset.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
obj = here / 'game-obj'
obj.mkdir(exist_ok=True)

subprocess.run([sys.executable, '-I', str(here / 'patch_vu1reset.py')], check=True)
includes = ['/I', str(vuaot), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
common = ['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20']
subprocess.run(common + ['/GL'] + includes + ['/Fo' + str(obj) + '\\', str(here / 'vu_core.cpp')], check=True)

rsp = (work / 'claude-iopcalls' / 'iopcalls-link.rsp').read_text()
old = '"' + str(work / 'claude-kickbulk' / 'game-obj' / 'vu_core.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj / 'vu_core.obj') + '"')
assert rsp.count('vu-gs-iopcalls.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopcalls.pgd', game / 'vu-gs-vu1reset.pgd')
rsp = rsp.replace('vu-gs-iopcalls.pgd', 'vu-gs-vu1reset.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopcalls.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopcalls.', 'ps2EntryRunner.vulkan-vu1reset.')
out = here / 'vu1reset-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu1reset.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-vu1reset.exe')
base = (game / 'run-iopcalls-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopcalls.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1reset.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter VU1 run start (claude-vu1reset): run-iopcalls-test.cmd, but each VU1 run clears the',
          'rem   interpreter timing arrays (about 4 KB) only when something may have written them since the',
          'rem   last clear; a translated program that runs to its end writes none of them.',
          'rem   --vu1-reset-old = clear them every run as before.',
          'set "PS2X_VU1_LAZY_RESET="',
          'for %%a in (%*) do if /i "%%~a"=="--vu1-reset-old" set "PS2X_VU1_LAZY_RESET=0"',
          'rem Everything below is run-iopcalls-test.cmd.']
(game / 'run-vu1reset-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-vu1reset-test.cmd')
