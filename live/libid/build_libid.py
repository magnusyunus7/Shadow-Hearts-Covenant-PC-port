# Builds ps2EntryRunner.vulkan-libid.exe: the heaphint build with this folder's iop_emulator.obj
# (patch_libid.py on claude-hotstatic's IOP sources: import handlers found by library id;
# PS2X_IOP_LIB_ID=0 = heaphint), and writes run-libid-test.cmd on top of run-heaphint-test.cmd.
# iop_spu2.h is unchanged, so iop_memory.obj stays spu2silent's. Run from build_libid.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

subprocess.run([sys.executable, '-I', str(here / 'patch_libid.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-heaphint' / 'heaphint-link.rsp').read_text()
old = '"' + str(work / 'claude-hotstatic' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(iop_obj) + '"')
assert rsp.count('vu-gs-heaphint.pgd') == 1
shutil.copyfile(game / 'vu-gs-heaphint.pgd', game / 'vu-gs-libid.pgd')
rsp = rsp.replace('vu-gs-heaphint.pgd', 'vu-gs-libid.pgd')
assert rsp.count('ps2EntryRunner.vulkan-heaphint.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-heaphint.', 'ps2EntryRunner.vulkan-libid.')
out = here / 'libid-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-libid.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-libid.exe')

base = (game / 'run-heaphint-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-heaphint.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-libid.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Sound CPU imports by library id (claude-libid): run-heaphint-test.cmd, but an IOP import call',
          'rem   classifies its library name once instead of comparing it with up to 22 names. Same handler.',
          'rem   --libid-old = the name compares, --libid-check = both, compared.',
          'set "PS2X_IOP_LIB_ID="',
          'for %%a in (%*) do if /i "%%~a"=="--libid-old" set "PS2X_IOP_LIB_ID=0"',
          'for %%a in (%*) do if /i "%%~a"=="--libid-check" set "PS2X_IOP_LIB_ID=2"',
          'rem Everything below is run-heaphint-test.cmd.']
(game / 'run-libid-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-libid-test.cmd')
