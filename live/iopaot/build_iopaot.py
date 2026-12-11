# Builds ps2EntryRunner.vulkan-iopaot.exe: the scan3 build with this folder's iop_emulator.obj
# (patch_iopaot.py) and iop_programs.obj (the sound driver translated by iop_gen.py; PS2X_IOP_AOT=0 =
# scan3), and writes run-iopaot-test.cmd on top of run-scan3-test.cmd. Run from build_iopaot.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
subprocess.run([sys.executable, '-I', str(here / 'patch_iopaot.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
emu = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{emu}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
prog = here / 'iop_programs.obj'
if not prog.exists() or max((here / f).stat().st_mtime for f in ('iop_programs.cpp', 'iop_aot.h', 'iop_aot_rt.h')) > prog.stat().st_mtime:
    subprocess.run(['cl', *flags, f'/I{src / "emulator"}', f'/Fo{prog}', str(here / 'iop_programs.cpp')], check=True)
rsp = (work / 'claude-scan3' / 'scan3-link.rsp').read_text()
old = '"' + str(work / 'claude-scan3' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(emu) + '" "' + str(prog) + '"')
assert rsp.count('vu-gs-scan3.pgd') == 1
shutil.copyfile(game / 'vu-gs-scan3.pgd', game / 'vu-gs-iopaot.pgd')
rsp = rsp.replace('vu-gs-scan3.pgd', 'vu-gs-iopaot.pgd')
assert rsp.count('ps2EntryRunner.vulkan-scan3.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-scan3.', 'ps2EntryRunner.vulkan-iopaot.')
out = here / 'iopaot-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopaot.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-iopaot.exe')
base = (game / 'run-scan3-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-scan3.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopaot.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Translated sound driver (claude-iopaot): run-scan3-test.cmd, but the game\'s sound driver runs as code',
          'rem   translated ahead of time instead of being interpreted.',
          'rem   --iop-interp = interpret it as before.',
          'set "PS2X_IOP_AOT="',
          'for %%a in (%*) do if /i "%%~a"=="--iop-interp" set "PS2X_IOP_AOT=0"',
          'rem Everything below is run-scan3-test.cmd.']
(game / 'run-iopaot-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-iopaot-test.cmd')
