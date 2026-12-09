# Builds ps2EntryRunner.vulkan-vu1par.exe: the vu1reg build with the run-to-run dependency study
# (patch_study.py on claude-kickbulk's vu_core.cpp; PS2X_VU1_PAR_STUDY=1 turns it on). Study only.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
obj = here / 'game-obj'
obj.mkdir(exist_ok=True)
subprocess.run([sys.executable, '-I', str(here / 'patch_study.py'), str(work / 'claude-kickbulk' / 'vu_core.cpp'),
                str(here / 'vu_core_study.cpp')], check=True)
includes = ['/I', str(vuaot), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
common = ['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20']
subprocess.run(common + ['/GL'] + includes + ['/Fo' + str(obj / 'vu_core.obj'), str(here / 'vu_core_study.cpp')],
               check=True)

rsp = (work / 'claude-vu1reg' / 'vu1reg-link.rsp').read_text()
old = '"' + str(work / 'claude-kickbulk' / 'game-obj' / 'vu_core.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj / 'vu_core.obj') + '"')
assert rsp.count('vu-gs-vu1reg.pgd') == 1
shutil.copyfile(game / 'vu-gs-vu1reg.pgd', game / 'vu-gs-vu1par.pgd')
rsp = rsp.replace('vu-gs-vu1reg.pgd', 'vu-gs-vu1par.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vu1reg.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vu1reg.', 'ps2EntryRunner.vulkan-vu1par.')
out = here / 'vu1par-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu1par.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-vu1par.exe')

base = (game / 'run-vu1reg-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1reg.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1par.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem VU1 run-to-run dependency study (claude-vu1par), study only: run-vu1reg-test.cmd with',
          'rem   ps2EntryRunner.vulkan-vu1par.exe. PS2X_VU1_PAR_STUDY=1 (set by bench runs) re-runs every',
          'rem   VU1 program three more times on the interpreter, so VU1-heavy scenes run much slower.',
          'rem Everything below is run-vu1reg-test.cmd.']
(game / 'run-vu1par-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-vu1par-test.cmd')
