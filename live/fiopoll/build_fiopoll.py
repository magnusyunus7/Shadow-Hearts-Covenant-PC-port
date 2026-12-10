# Builds ps2EntryRunner.vulkan-fiopoll.exe: the schedlite build with this folder's iop_emulator.obj
# (patch_fiopoll.py on claude-spu2batch's IOP sources; PS2X_IOP_FIO_POLL_US=0 = schedlite), and writes
# run-fiopoll-test.cmd on top of run-schedlite-test.cmd. Run from build_fiopoll.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
subprocess.run([sys.executable, '-I', str(here / 'patch_fiopoll.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
rsp = (work / 'claude-schedlite' / 'schedlite-link.rsp').read_text()
old = '"' + str(work / 'claude-spu2batch' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-schedlite.pgd') == 1
shutil.copyfile(game / 'vu-gs-schedlite.pgd', game / 'vu-gs-fiopoll.pgd')
rsp = rsp.replace('vu-gs-schedlite.pgd', 'vu-gs-fiopoll.pgd')
assert rsp.count('ps2EntryRunner.vulkan-schedlite.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-schedlite.', 'ps2EntryRunner.vulkan-fiopoll.')
out = here / 'fiopoll-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-fiopoll.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-fiopoll.exe')
base = (game / 'run-schedlite-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-schedlite.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-fiopoll.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter file-module poll (claude-fiopoll): run-schedlite-test.cmd, but the game\'s IOP file module',
          'rem   looks for new commands every 1 ms instead of every 0.1 ms (its thread woke 10,000 times a',
          'rem   second to find nothing). Commands in progress run back to back as before.',
          'rem   --fio-old = the game\'s 0.1 ms.',
          'set "PS2X_IOP_FIO_POLL_US="',
          'for %%a in (%*) do if /i "%%~a"=="--fio-old" set "PS2X_IOP_FIO_POLL_US=0"',
          'rem Everything below is run-schedlite-test.cmd.']
(game / 'run-fiopoll-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-fiopoll-test.cmd')
