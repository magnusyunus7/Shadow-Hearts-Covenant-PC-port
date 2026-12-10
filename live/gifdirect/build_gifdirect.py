# Builds ps2EntryRunner.vulkan-gifdirect.exe: the fiopoll build with this folder's ps2_gif_arbiter.obj
# (patch_gifdirect.py on claude-gifpool's source; PS2X_GIF_DIRECT=0 = fiopoll), and writes
# run-gifdirect-test.cmd on top of run-fiopoll-test.cmd. Run from build_gifdirect.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
gtlite = work / 'claude-gtlite'
subprocess.run([sys.executable, '-I', str(here / 'patch_gifdirect.py')], check=True)

# Same compiler flags as claude-gifpool's object (claude-gtlite runtime-compile.rsp, this source).
rt = (gtlite / 'runtime-compile.rsp').read_text()
for old, new in ((gtlite / 'PS2_RUNTIME_FUSION.obj', here / 'ps2_gif_arbiter.obj'),
                 (gtlite / 'ps2_runtime_fusion.cpp', here / 'ps2_gif_arbiter.cpp'),
                 (gtlite / 'gtlite-runtime.pdb', here / 'gifdirect.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'gif-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-fiopoll' / 'fiopoll-link.rsp').read_text()
old = '"' + str(work / 'claude-gifpool' / 'ps2_gif_arbiter.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'ps2_gif_arbiter.obj') + '"')
assert rsp.count('vu-gs-fiopoll.pgd') == 1
shutil.copyfile(game / 'vu-gs-fiopoll.pgd', game / 'vu-gs-gifdirect.pgd')
rsp = rsp.replace('vu-gs-fiopoll.pgd', 'vu-gs-gifdirect.pgd')
assert rsp.count('ps2EntryRunner.vulkan-fiopoll.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-fiopoll.', 'ps2EntryRunner.vulkan-gifdirect.')
out = here / 'gifdirect-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-gifdirect.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-gifdirect.exe')
base = (game / 'run-fiopoll-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-fiopoll.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gifdirect.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem GS packets without an extra copy (claude-gifdirect): run-fiopoll-test.cmd, but VU1 and VIF1 DIRECT',
          'rem   packets go from the GIF arbiter to the GS frontend without being copied first when nothing',
          'rem   else is queued (the copy was handed on and dropped straight away).',
          'rem   --gif-copy = copy every packet as before.',
          'set "PS2X_GIF_DIRECT="',
          'for %%a in (%*) do if /i "%%~a"=="--gif-copy" set "PS2X_GIF_DIRECT=0"',
          'rem Everything below is run-fiopoll-test.cmd.']
(game / 'run-gifdirect-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-gifdirect-test.cmd')
