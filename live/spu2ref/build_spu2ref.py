# Builds ps2EntryRunner.vulkan-spu2ref.exe: the dmarun build with this folder's iop_emulator.obj and
# iop_memory.obj (patch_spu2ref.py on claude-libid's IOP sources: the SPU2 instance kept after the
# first call, the library-id test inline; PS2X_SPU2_REF=0 = the old spu2()), and writes
# run-spu2ref-test.cmd on top of run-dmarun-test.cmd. Run from build_spu2ref.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

subprocess.run([sys.executable, '-I', str(here / 'patch_spu2ref.py')], check=True)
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

rsp = (work / 'claude-dmarun' / 'dmarun-link.rsp').read_text()
for old, new in ((work / 'claude-libid' / 'iop_emulator.obj', iop_obj), (work / 'claude-spu2silent' / 'iop_memory.obj', mem_obj)):
    old = '"' + str(old) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(new) + '"')
assert rsp.count('vu-gs-dmarun.pgd') == 1
shutil.copyfile(game / 'vu-gs-dmarun.pgd', game / 'vu-gs-spu2ref.pgd')
rsp = rsp.replace('vu-gs-dmarun.pgd', 'vu-gs-spu2ref.pgd')
assert rsp.count('ps2EntryRunner.vulkan-dmarun.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-dmarun.', 'ps2EntryRunner.vulkan-spu2ref.')
out = here / 'spu2ref-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-spu2ref.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-spu2ref.exe')

base = (game / 'run-dmarun-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-dmarun.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2ref.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter SPU2 access (claude-spu2ref): run-dmarun-test.cmd, but the sound chip object is found',
          'rem   through a kept pointer instead of a start-up-checked static on every access, and the',
          'rem   import library-id test is inlined. Same object, same handlers. --spu2ref-old = the old static.',
          'set "PS2X_SPU2_REF="',
          'for %%a in (%*) do if /i "%%~a"=="--spu2ref-old" set "PS2X_SPU2_REF=0"',
          'rem Everything below is run-dmarun-test.cmd.']
(game / 'run-spu2ref-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-spu2ref-test.cmd')
