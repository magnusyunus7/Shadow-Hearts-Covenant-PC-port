# Builds ps2EntryRunner.vulkan-hotstatic.exe: the onelookup build with this folder's
# PS2_RUNTIME_FUSION.obj and iop_emulator.obj (patch_hot.py: hot-path switches read once and kept;
# PS2X_HOT_STATICS=0 = onelookup), and writes run-hotstatic-test.cmd on top of run-onelookup-test.cmd.
# Run from build_hotstatic.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
onelookup = work / 'claude-onelookup'
silent = work / 'claude-spu2silent'
port = Path('C:/shc/port')

subprocess.run([sys.executable, '-I', str(here / 'patch_hot.py')], check=True)

# Runtime object: claude-onelookup's compile line on this folder's copy.
rt = (onelookup / 'runtime-compile.rsp').read_text()
for old, new in ((onelookup / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (onelookup / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
                 (onelookup / 'onelookup-runtime.pdb', here / 'hotstatic-runtime.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

# IOP object: claude-spu2silent's flags. Only iop_emulator.cpp changed (iop_spu2.h did not), so
# iop_memory.obj stays spu2silent's.
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)

rsp = (onelookup / 'onelookup-link.rsp').read_text()
for old_obj, new_obj in ((onelookup / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                         (silent / 'iop_emulator.obj', iop_obj)):
    old = '"' + str(old_obj) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(new_obj) + '"')
assert rsp.count('vu-gs-onelookup.pgd') == 1
shutil.copyfile(game / 'vu-gs-onelookup.pgd', game / 'vu-gs-hotstatic.pgd')
rsp = rsp.replace('vu-gs-onelookup.pgd', 'vu-gs-hotstatic.pgd')
assert rsp.count('ps2EntryRunner.vulkan-onelookup.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-onelookup.', 'ps2EntryRunner.vulkan-hotstatic.')
out = here / 'hotstatic-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-hotstatic.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-hotstatic.exe')

base = (game / 'run-onelookup-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-onelookup.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-hotstatic.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Lighter hot paths (claude-hotstatic): run-onelookup-test.cmd, but settings read on every guest call,',
          'rem   loop checkpoint and sound-CPU step are read once and kept instead of passing a thread-safe',
          'rem   start-up check each time. Same values. --hot-old = the old reads.',
          'set "PS2X_HOT_STATICS="',
          'for %%a in (%*) do if /i "%%~a"=="--hot-old" set "PS2X_HOT_STATICS=0"',
          'rem Everything below is run-onelookup-test.cmd.']
(game / 'run-hotstatic-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-hotstatic-test.cmd')
