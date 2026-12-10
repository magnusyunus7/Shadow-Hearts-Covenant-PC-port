# Builds ps2EntryRunner.vulkan-heaphint.exe: the inline build with this folder's PS2_RUNTIME_FUSION.obj
# (patch_hint.py on claude-hotstatic's runtime source: guest malloc starts at the first free block;
# PS2X_GUEST_HEAP_HINT=0 = inline), and writes run-heaphint-test.cmd on top of run-inline-test.cmd.
# Run from build_heaphint.cmd (after claude-inline's build).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
hot = work / 'claude-hotstatic'

subprocess.run([sys.executable, '-I', str(here / 'patch_hint.py')], check=True)
shutil.copyfile(hot / 'live_probe.h', here / 'live_probe.h')
rt = (hot / 'runtime-compile.rsp').read_text()
for old, new in ((hot / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (hot / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
                 (hot / 'hotstatic-runtime.pdb', here / 'heaphint-runtime.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-inline' / 'inline-link.rsp').read_text()
old = '"' + str(hot / 'PS2_RUNTIME_FUSION.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_RUNTIME_FUSION.obj') + '"')
assert rsp.count('vu-gs-inline.pgd') == 1
shutil.copyfile(game / 'vu-gs-inline.pgd', game / 'vu-gs-heaphint.pgd')
rsp = rsp.replace('vu-gs-inline.pgd', 'vu-gs-heaphint.pgd')
assert rsp.count('ps2EntryRunner.vulkan-inline.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-inline.', 'ps2EntryRunner.vulkan-heaphint.')
out = here / 'heaphint-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-heaphint.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-heaphint.exe')

base = (game / 'run-inline-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-inline.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-heaphint.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Shorter guest malloc walk (claude-heaphint): run-inline-test.cmd, but the game\'s malloc starts its',
          'rem   first-fit search at the first free block instead of block 0. Same block chosen.',
          'rem   --hint-old = walk from block 0, --hint-check = verify the hint on every malloc.',
          'set "PS2X_GUEST_HEAP_HINT="',
          'for %%a in (%*) do if /i "%%~a"=="--hint-old" set "PS2X_GUEST_HEAP_HINT=0"',
          'for %%a in (%*) do if /i "%%~a"=="--hint-check" set "PS2X_GUEST_HEAP_HINT=2"',
          'rem Everything below is run-inline-test.cmd.']
(game / 'run-heaphint-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-heaphint-test.cmd')
