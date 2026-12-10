# Builds ps2EntryRunner.vulkan-iopcalls.exe: the gifdirect build plus this folder's iop_imports.obj
# and iop_emulator.obj (patch_iopcalls.py on claude-fiopoll's IOP sources; PS2X_IOP_RESOLVE_CACHE=0 and
# PS2X_IOP_IOSTEP=0 = gifdirect), and writes
# run-iopcalls-test.cmd on top of run-gifdirect-test.cmd. Run from build_iopcalls.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
subprocess.run([sys.executable, '-I', str(here / 'patch_iopcalls.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
obj = here / 'iop_imports.obj'
subprocess.run(['cl', *flags, f'/Fo{obj}', str(src / 'emulator' / 'imports' / 'iop_imports.cpp')], check=True)
emu = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{emu}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
rsp = (work / 'claude-gifdirect' / 'gifdirect-link.rsp').read_text()
lib = '"C:\\shc\\port\\out\\dbg\\ps2xRuntime\\Release\\ps2_runtime.lib"'
assert rsp.count(lib) == 1, lib
rsp = rsp.replace(lib, '"' + str(obj) + '" ' + lib)
old = '"' + str(work / 'claude-fiopoll' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(emu) + '"')
assert rsp.count('vu-gs-gifdirect.pgd') == 1
shutil.copyfile(game / 'vu-gs-gifdirect.pgd', game / 'vu-gs-iopcalls.pgd')
rsp = rsp.replace('vu-gs-gifdirect.pgd', 'vu-gs-iopcalls.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gifdirect.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gifdirect.', 'ps2EntryRunner.vulkan-iopcalls.')
out = here / 'iopcalls-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopcalls.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-iopcalls.exe')
base = (game / 'run-gifdirect-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gifdirect.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopcalls.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter IOP calls (claude-iopcalls): run-gifdirect-test.cmd, but the IOP keeps the last answers of',
          'rem   its guest library lookup (sound driver calls into libsd) until a library changes, and the',
          'rem   instruction that ends a fast IOP batch (sound register access, import call) runs at once.',
          'rem   --resolve-walk = look up every call as before; --iostep-old = go round the loop first as before.',
          'set "PS2X_IOP_RESOLVE_CACHE="',
          'set "PS2X_IOP_IOSTEP="',
          'for %%a in (%*) do if /i "%%~a"=="--resolve-walk" set "PS2X_IOP_RESOLVE_CACHE=0"',
          'for %%a in (%*) do if /i "%%~a"=="--iostep-old" set "PS2X_IOP_IOSTEP=0"',
          'rem Everything below is run-gifdirect-test.cmd.']
(game / 'run-iopcalls-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-iopcalls-test.cmd')
