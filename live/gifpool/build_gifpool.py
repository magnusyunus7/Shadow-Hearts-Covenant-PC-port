# Builds ps2EntryRunner.vulkan-gifpool.exe: the heapfast build plus this folder's ps2_gif_arbiter.obj
# (GIF packet buffers reused, patch_gifpool.py), and writes run-gifpool-test.cmd. Build heapfast first.
# Run from build_gifpool.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
gtlite = work / 'claude-gtlite'
heapfast = work / 'claude-heapfast'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_gifpool.py')], check=True)

# Same compiler flags as the runtime object (claude-gtlite\runtime-compile.rsp), this source.
rt = (gtlite / 'runtime-compile.rsp').read_text()
for old, new in ((gtlite / 'PS2_RUNTIME_FUSION.obj', here / 'ps2_gif_arbiter.obj'),
                 (gtlite / 'ps2_runtime_fusion.cpp', here / 'ps2_gif_arbiter.cpp'),
                 (gtlite / 'gtlite-runtime.pdb', here / 'gifpool.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'gif-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

rsp = (heapfast / 'heapfast-link.rsp').read_text()
lib = '"C:\\shc\\port\\out\\dbg\\ps2xRuntime\\Release\\ps2_runtime.lib"'
assert rsp.count(lib) == 1, lib
rsp = rsp.replace(lib, f'"{here / "ps2_gif_arbiter.obj"}" {lib}')
assert rsp.count('vu-gs-heapfast.pgd') == 1
shutil.copyfile(game / 'vu-gs-heapfast.pgd', game / 'vu-gs-gifpool.pgd')
rsp = rsp.replace('vu-gs-heapfast.pgd', 'vu-gs-gifpool.pgd')
assert rsp.count('ps2EntryRunner.vulkan-heapfast.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-heapfast.', 'ps2EntryRunner.vulkan-gifpool.')
out = here / 'gifpool-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-gifpool.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower() or 'LNK4006' in line:
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-gifpool.exe')

base = (game / 'run-heapfast-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-heapfast.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gifpool.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Reused GIF packet buffers (claude-gifpool): the heapfast build (run-heapfast-test.cmd), but',
    'rem   the GIF arbiter reuses packet buffers instead of allocating and freeing one per packet',
    'rem   (about 2% of the VU1 worker in cutscenes). Same packets. PS2X_GIF_POOL=0 (or --no-pool) = old.',
    'set "PS2X_GIF_POOL="',
    'if /i "%~1"=="--no-pool" set "PS2X_GIF_POOL=0"',
    'rem Everything below is run-heapfast-test.cmd.',
]
(game / 'run-gifpool-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-gifpool-test.cmd')
