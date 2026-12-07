# Builds ps2EntryRunner.vulkan-gsbattle.exe: the cdseek build with this folder's GS_FRONTEND.obj (batch
# reaper + footprint cache, patch_reap.py + patch_foot.py) and GS_CPU_BACKEND.obj (clutfast CLUT loads, upload
# threshold, GPU sprite minimum, patch_clut.py), and writes
# run-gsbattle-test.cmd next to it. Build the objects first with build_objs.cmd. Run from
# build_gsbattle.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-cdseek' / 'cdseek-link.rsp').read_text()
for old in (work / 'claude-vsyncsnap' / 'GS_FRONTEND.obj', work / 'claude-t4upload' / 'GS_CPU_BACKEND.obj'):
    assert rsp.count(f'"{old}"') == 1, old
    rsp = rsp.replace(f'"{old}"', f'"{here / old.name}"')
assert rsp.count('vu-gs-cdseek.pgd') == 1
shutil.copyfile(game / 'vu-gs-cdseek.pgd', game / 'vu-gs-gsbattle.pgd')
rsp = rsp.replace('vu-gs-cdseek.pgd', 'vu-gs-gsbattle.pgd')
assert rsp.count('ps2EntryRunner.vulkan-cdseek.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-cdseek.', 'ps2EntryRunner.vulkan-gsbattle.')
out = here / 'gsbattle-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-gsbattle.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-gsbattle.exe')

# Launcher: a header for this build, then run-cdseek-test.cmd with the runner override changed.
base = (game / 'run-cdseek-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-cdseek.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsbattle.exe"')
# The body clears PS2X_GS_GPU_MIN_PIXELS (gsraster's switch); --gs-old must set it after that.
clear = 'set "PS2X_GS_GPU_MIN_PIXELS="'
assert body.count(clear) == 1
body = body.replace(clear, clear + '\r\nif /i "%~1"=="--gs-old" set "PS2X_GS_GPU_MIN_PIXELS=0"')
header = [
    '@echo off',
    'setlocal',
    'rem Lighter GS thread (claude-gsbattle): the cdseek build (run-cdseek-test.cmd), but the GS thread',
    'rem   (the limit in battles and towns) does less: finished command batches are freed by a helper',
    'rem   thread, CLUT (palette) loads reuse their VRAM addresses per palette (claude-clutfast),',
    'rem   palette-format uploads of 16384+ pixels (was 65536+) use several threads, the page footprint',
    'rem   of a draw is reused while the draw state is unchanged, and sprites under 65536 pixels are',
    'rem   drawn by the CPU helpers instead of waiting for the GPU. Same pictures.',
    'rem   Off one by one: PS2X_GS_REAP=0, PS2X_GS_CLUT_FAST=0, PS2X_GS_UPLOAD_PAR_MIN=65536,',
    'rem   PS2X_GS_FOOT_CACHE=0, PS2X_GS_GPU_MIN_PIXELS=0; --gs-old = all five off.',
    'set "PS2X_GS_REAP="',
    'set "PS2X_GS_CLUT_FAST="',
    'set "PS2X_GS_UPLOAD_PAR_MIN="',
    'set "PS2X_GS_FOOT_CACHE="',
    'if /i "%~1"=="--gs-old" (set "PS2X_GS_REAP=0" & set "PS2X_GS_CLUT_FAST=0" & set "PS2X_GS_UPLOAD_PAR_MIN=65536" & set "PS2X_GS_FOOT_CACHE=0")',
    'rem Everything below is run-cdseek-test.cmd.',
]
(game / 'run-gsbattle-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-gsbattle-test.cmd')
