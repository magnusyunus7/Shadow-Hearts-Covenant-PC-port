# Builds ps2EntryRunner.vulkan-vu1mt.exe: the safety build with this folder's vu_core, PS2_MEMORY and
# ps2_vif1_interpreter objects (patch_vu1mt.py), and writes run-vu1mt-test.cmd on top of
# run-safety-test.cmd. Run from build_vu1mt.cmd (--compile-only: just the objects).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
subprocess.run([sys.executable, '-I', str(here / 'patch_vu1mt.py')], check=True)

# VU1 core: as claude-playlog built it
includes = ['/I', str(work / 'claude-vuaot'), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/GL']
               + includes + ['/Fo' + str(here / 'vu_core.obj'), str(here / 'vu_core.cpp')], check=True)
# PS2_MEMORY: as claude-dmarun
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)
# VIF1: as claude-vifimg
old = work / 'claude-vifimg'
flags = (old / 'vif-compile.rsp').read_text().replace(str(old), str(here))
(here / 'vif-compile.rsp').write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{here / "vif-compile.rsp"}'], cwd=game, check=True)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-safety' / 'safety-link.rsp').read_text()
for a, b in ((work / 'claude-playlog' / 'game-obj' / 'vu_core.obj', here / 'vu_core.obj'),
             (work / 'claude-dmarun' / 'PS2_MEMORY.obj', here / 'PS2_MEMORY.obj'),
             (old / 'ps2_vif1_interpreter.obj', here / 'ps2_vif1_interpreter.obj')):
    assert rsp.count(f'"{a}"') == 1, a
    rsp = rsp.replace(f'"{a}"', f'"{b}"')
assert rsp.count('vu-gs-safety.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-safety.') >= 3
shutil.copyfile(game / 'vu-gs-safety.pgd', game / 'vu-gs-vu1mt.pgd')
rsp = rsp.replace('vu-gs-safety.pgd', 'vu-gs-vu1mt.pgd')
rsp = rsp.replace('ps2EntryRunner.vulkan-safety.', 'ps2EntryRunner.vulkan-vu1mt.')
out = here / 'vu1mt-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu1mt.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-vu1mt.exe')

base = (game / 'run-safety-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-safety.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Drawing programs on several cores (claude-vu1mt): run-safety-test.cmd, but the two VU1 programs\n'
               'rem   that take most of the time in towns run on three helper threads.\n'
               'rem   --vu1-one = on one thread as before, --vu1-check = also run as before and compared (slow).\n'
               'set "PS2X_VU1_PAR="\n'
               'for %%a in (%*) do if /i "%%~a"=="--vu1-one" set "PS2X_VU1_PAR=0"\n'
               'for %%a in (%*) do if /i "%%~a"=="--vu1-check" set "PS2X_VU1_PAR=2"\n'
               'rem Everything below is run-safety-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('safety', 'vu1mt'))
(game / 'run-vu1mt-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-vu1mt-test.cmd')
