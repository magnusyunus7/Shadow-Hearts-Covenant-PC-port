# Builds ps2EntryRunner.vulkan-scan3.exe: the vu1all build with this folder's iop_emulator.obj
# (patch_scan3.py on claude-iopcalls' IOP sources; PS2X_IOP_SCAN3=0 = vu1all), and writes
# run-scan3-test.cmd on top of run-vu1all-test.cmd. Run from build_scan3.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
subprocess.run([sys.executable, '-I', str(here / 'patch_scan3.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
emu = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{emu}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
rsp = (work / 'claude-vu1all' / 'vu1all-link.rsp').read_text()
old = '"' + str(work / 'claude-iopcalls' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(emu) + '"')
assert rsp.count('vu-gs-vu1all.pgd') == 1
shutil.copyfile(game / 'vu-gs-vu1all.pgd', game / 'vu-gs-scan3.pgd')
rsp = rsp.replace('vu-gs-vu1all.pgd', 'vu-gs-scan3.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vu1all.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vu1all.', 'ps2EntryRunner.vulkan-scan3.')
out = here / 'scan3-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-scan3.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-scan3.exe')
base = (game / 'run-vu1all-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1all.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-scan3.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter music (claude-scan3): run-vu1all-test.cmd, but the sound driver loop that some areas\' music',
          'rem   runs all the time (128 channels tested one by one, one or two in use) skips the unused channels.',
          'rem   --scan3-old = test every channel as before.',
          'set "PS2X_IOP_SCAN3="',
          'set "PS2X_IOP_PROF="',
          'for %%a in (%*) do if /i "%%~a"=="--scan3-old" set "PS2X_IOP_SCAN3=0"',
          'rem Everything below is run-vu1all-test.cmd.']
(game / 'run-scan3-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-scan3-test.cmd')
