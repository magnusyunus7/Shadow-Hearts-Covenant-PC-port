# Builds ps2EntryRunner.vulkan-iopfast2.exe: the iopvoice build with this folder's iop_emulator.obj
# (patch_fast2.py on claude-iopvoice's patched IOP sources: the IOP fast path runs its batches with
# the CPU state in locals, iop_run2.h; PS2X_IOP_FAST2=0 = iopvoice).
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
shutil.copytree(work / 'claude-iopvoice' / 'src', src)
subprocess.run([sys.executable, '-I', str(here / 'patch_fast2.py')], check=True)

# Same flags as claude-iopvoice (and claude-smoothaudio before it).
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)

rsp = (work / 'claude-iopvoice' / 'iopvoice-link.rsp').read_text()
old = '"' + str(work / 'claude-iopvoice' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(iop_obj) + '"')
assert rsp.count('vu-gs-iopvoice.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopvoice.pgd', game / 'vu-gs-iopfast2.pgd')
rsp = rsp.replace('vu-gs-iopvoice.pgd', 'vu-gs-iopfast2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopvoice.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopvoice.', 'ps2EntryRunner.vulkan-iopfast2.')
out = here / 'iopfast2-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopfast2.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iopfast2.exe')

base = (game / 'run-iopvoice-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopvoice.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopfast2.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Faster IOP interpreter loop (claude-iopfast2): run-iopvoice-test.cmd, but the IOP fast path',
          'rem   runs its batches with the CPU state in locals and tests the loop-skip addresses with a bit per',
          'rem   RAM word. Same instructions, same results, same instruction counts.',
          'rem   --fast2-old = the old loop, --fast2-check = run both loops on every batch and compare (slower),',
          'rem   --fast2-time = alternate old and new loop and print TSC ticks per IOP instruction for each.',
          'set "PS2X_IOP_FAST2="',
          'for %%a in (%*) do if /i "%%~a"=="--fast2-old" set "PS2X_IOP_FAST2=0"',
          'for %%a in (%*) do if /i "%%~a"=="--fast2-check" set "PS2X_IOP_FAST2=2"',
          'for %%a in (%*) do if /i "%%~a"=="--fast2-time" set "PS2X_IOP_FAST2=3"',
          'rem Everything below is run-iopvoice-test.cmd.']
(game / 'run-iopfast2-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-iopfast2-test.cmd')
