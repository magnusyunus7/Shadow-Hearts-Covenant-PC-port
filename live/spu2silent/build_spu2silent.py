# Builds ps2EntryRunner.vulkan-spu2silent.exe: the iopfast2 build with this folder's iop_emulator.obj
# and iop_memory.obj (patch_silent.py on claude-iopfast2's IOP sources: silent SPU2 voices step in one
# go; PS2X_SPU2_SILENT=0 = iopfast2). Both objects include iop_spu2.h, so both are rebuilt from this
# tree (the linker keeps one copy of its inline functions).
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
shutil.copytree(work / 'claude-iopfast2' / 'src', src)
subprocess.run([sys.executable, '-I', str(here / 'patch_silent.py')], check=True)

# Same flags as claude-iopfast2 (and claude-smoothaudio, which also built both objects).
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
mem_obj = here / 'iop_memory.obj'
subprocess.run(['cl', *flags, f'/Fo{mem_obj}', str(src / 'emulator' / 'core' / 'iop_memory.cpp')], check=True)

rsp = (work / 'claude-iopfast2' / 'iopfast2-link.rsp').read_text()
old = '"' + str(work / 'claude-iopfast2' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(iop_obj) + '"')
old_mem = '"' + str(work / 'claude-smoothaudio' / 'iop_memory.obj') + '"'
assert rsp.count(old_mem) == 1, old_mem
rsp = rsp.replace(old_mem, '"' + str(mem_obj) + '"')
assert rsp.count('vu-gs-iopfast2.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopfast2.pgd', game / 'vu-gs-spu2silent.pgd')
rsp = rsp.replace('vu-gs-iopfast2.pgd', 'vu-gs-spu2silent.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopfast2.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopfast2.', 'ps2EntryRunner.vulkan-spu2silent.')
out = here / 'spu2silent-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-spu2silent.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-spu2silent.exe')

base = (game / 'run-iopfast2-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopfast2.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2silent.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter sound mixing (claude-spu2silent): run-iopfast2-test.cmd, but released SPU2 voices, which',
          'rem   keep stepping through sound RAM for their loop-end flags, move in one go per sample instead of',
          'rem   one position at a time. Same blocks visited, same flags and addresses.',
          'rem   --silent-old = the old stepping, --silent-check = both, compared, --silent-time = alternate and time.',
          'set "PS2X_SPU2_SILENT="',
          'for %%a in (%*) do if /i "%%~a"=="--silent-old" set "PS2X_SPU2_SILENT=0"',
          'for %%a in (%*) do if /i "%%~a"=="--silent-check" set "PS2X_SPU2_SILENT=2"',
          'for %%a in (%*) do if /i "%%~a"=="--silent-time" set "PS2X_SPU2_SILENT=3"',
          'rem Everything below is run-iopfast2-test.cmd.']
(game / 'run-spu2silent-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-spu2silent-test.cmd')
