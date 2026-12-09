# Builds ps2EntryRunner.vulkan-iopret.exe: the vu1reg build with this folder's iop_emulator.obj
# (patch_iopret.py: lighter IOP function returns and import calls; PS2X_IOP_FAST_RET=0 = old).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-smoothaudio' / 'src', src)
subprocess.run([sys.executable, '-I', str(here / 'patch_iopret.py')], check=True)

# Same flags as claude-smoothaudio (and claude-iopscan before it).
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)

rsp = (work / 'claude-vu1reg' / 'vu1reg-link.rsp').read_text()
old = '"' + str(work / 'claude-smoothaudio' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(iop_obj) + '"')
assert rsp.count('vu-gs-vu1reg.pgd') == 1
shutil.copyfile(game / 'vu-gs-vu1reg.pgd', game / 'vu-gs-iopret.pgd')
rsp = rsp.replace('vu-gs-vu1reg.pgd', 'vu-gs-iopret.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vu1reg.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vu1reg.', 'ps2EntryRunner.vulkan-iopret.')
out = here / 'iopret-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopret.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iopret.exe')

base = (game / 'run-vu1reg-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1reg.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopret.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter sound CPU calls (claude-iopret): run-vu1reg-test.cmd, but the IOP interpreter fast path',
          'rem   runs plain `jr ra` returns itself instead of handing each one to the slow step(), import',
          'rem   stubs are decoded straight from RAM, and library names are compared without CRT calls.',
          'rem   Same instructions, counts and import calls. --ret-old = old behaviour,',
          'rem   --ret-check = also compare all three with the old code (slower).',
          'set "PS2X_IOP_FAST_RET="',
          'for %%a in (%*) do if /i "%%~a"=="--ret-old" set "PS2X_IOP_FAST_RET=0"',
          'for %%a in (%*) do if /i "%%~a"=="--ret-check" set "PS2X_IOP_FAST_RET=2"',
          'rem Everything below is run-vu1reg-test.cmd.']
(game / 'run-iopret-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-iopret-test.cmd')
