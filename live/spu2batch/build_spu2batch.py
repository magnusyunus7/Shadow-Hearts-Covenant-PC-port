# Builds ps2EntryRunner.vulkan-spu2batch.exe: the spu2ref build with this folder's iop_emulator.obj and
# iop_memory.obj (patch_batch.py on claude-spu2ref's IOP sources: silent SPU2 voices step once per mix
# call; PS2X_SPU2_BATCH=0 = spu2ref), and writes run-spu2batch-test.cmd on top of run-spu2ref-test.cmd.
# Run from build_spu2batch.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

subprocess.run([sys.executable, '-I', str(here / 'patch_batch.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
mem_obj = here / 'iop_memory.obj'
subprocess.run(['cl', *flags, f'/Fo{mem_obj}', str(src / 'emulator' / 'core' / 'iop_memory.cpp')], check=True)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-spu2ref' / 'spu2ref-link.rsp').read_text()
for old, new in ((work / 'claude-spu2ref' / 'iop_emulator.obj', iop_obj), (work / 'claude-spu2ref' / 'iop_memory.obj', mem_obj)):
    old = '"' + str(old) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(new) + '"')
assert rsp.count('vu-gs-spu2ref.pgd') == 1
shutil.copyfile(game / 'vu-gs-spu2ref.pgd', game / 'vu-gs-spu2batch.pgd')
rsp = rsp.replace('vu-gs-spu2ref.pgd', 'vu-gs-spu2batch.pgd')
assert rsp.count('ps2EntryRunner.vulkan-spu2ref.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-spu2ref.', 'ps2EntryRunner.vulkan-spu2batch.')
out = here / 'spu2batch-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-spu2batch.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-spu2batch.exe')

base = (game / 'run-spu2ref-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2ref.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2batch.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter sound mixing (claude-spu2batch): run-spu2ref-test.cmd, but silent SPU2 voices step once',
          'rem   per mix call (all its samples at once) instead of once per sample. Same voice states.',
          'rem   --batch-old = once per sample, --batch-check = both, compared.',
          'set "PS2X_SPU2_BATCH="',
          'for %%a in (%*) do if /i "%%~a"=="--batch-old" set "PS2X_SPU2_BATCH=0"',
          'for %%a in (%*) do if /i "%%~a"=="--batch-check" set "PS2X_SPU2_BATCH=2"',
          'rem Everything below is run-spu2ref-test.cmd.']
(game / 'run-spu2batch-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-spu2batch-test.cmd')
