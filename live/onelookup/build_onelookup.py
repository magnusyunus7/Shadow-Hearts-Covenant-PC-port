# Builds ps2EntryRunner.vulkan-onelookup.exe: the spu2silent build with this folder's
# PS2_RUNTIME_FUSION.obj (patch_onelookup.py on claude-steady's ps2_runtime_fusion.cpp, compiled with
# claude-steady's compile line; PS2X_DISPATCH_ONE_LOOKUP=0 = spu2silent), and writes
# run-onelookup-test.cmd on top of run-spu2silent-test.cmd. Run from build_onelookup.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
steady = work / 'claude-steady'

subprocess.run([sys.executable, '-I', str(here / 'patch_onelookup.py')], check=True)
rt = (steady / 'runtime-compile.rsp').read_text()
for old, new in ((steady / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (steady / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
                 (steady / 'steady-runtime.pdb', here / 'onelookup-runtime.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-spu2silent' / 'spu2silent-link.rsp').read_text()
old = '"' + str(steady / 'PS2_RUNTIME_FUSION.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_RUNTIME_FUSION.obj') + '"')
assert rsp.count('vu-gs-spu2silent.pgd') == 1
shutil.copyfile(game / 'vu-gs-spu2silent.pgd', game / 'vu-gs-onelookup.pgd')
rsp = rsp.replace('vu-gs-spu2silent.pgd', 'vu-gs-onelookup.pgd')
assert rsp.count('ps2EntryRunner.vulkan-spu2silent.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-spu2silent.', 'ps2EntryRunner.vulkan-onelookup.')
out = here / 'onelookup-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-onelookup.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-onelookup.exe')

base = (game / 'run-spu2silent-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-spu2silent.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-onelookup.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem One lookup per guest call (claude-onelookup): run-spu2silent-test.cmd, but a guest call finds its',
          'rem   target once instead of checking it and then fetching it again. Same function, same dispatch history.',
          'rem   --lookup-old = the old double lookup, --lookup-check = both, compared.',
          'set "PS2X_DISPATCH_ONE_LOOKUP="',
          'for %%a in (%*) do if /i "%%~a"=="--lookup-old" set "PS2X_DISPATCH_ONE_LOOKUP=0"',
          'for %%a in (%*) do if /i "%%~a"=="--lookup-check" set "PS2X_DISPATCH_ONE_LOOKUP=2"',
          'rem Everything below is run-spu2silent-test.cmd.']
(game / 'run-onelookup-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-onelookup-test.cmd')
