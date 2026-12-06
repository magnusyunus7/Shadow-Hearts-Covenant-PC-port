# Builds ps2EntryRunner.vulkan-titlesimd.exe: the titletri build (gyseam + fast T4HH/T4HL sampling)
# with this folder's GS_CPU_BACKEND.obj (8-wide triangle spans, simd_tri.inc; PS2X_GS_SIMD_TRI=0
# turns them off), and writes run-titlesimd-test.cmd next to it. Build GS_CPU_BACKEND.obj first with
# build_bench.cmd. Run from build_titlesimd.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-titletri' / 'titletri-link.rsp').read_text()
old_obj = str(work / 'claude-titletri' / 'GS_CPU_BACKEND.obj')
assert rsp.count(f'"{old_obj}"') == 1, old_obj
rsp = rsp.replace(f'"{old_obj}"', f'"{here / "GS_CPU_BACKEND.obj"}"')
assert rsp.count('vu-gs-titletri.pgd') == 1
shutil.copyfile(game / 'vu-gs-titletri.pgd', game / 'vu-gs-titlesimd.pgd')
rsp = rsp.replace('vu-gs-titletri.pgd', 'vu-gs-titlesimd.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titletri.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titletri.', 'ps2EntryRunner.vulkan-titlesimd.')
out = here / 'titlesimd-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-titlesimd.exe')

# Launcher: a header for this build, then run-gyseam-test.cmd with the runner override changed.
base = (game / 'run-gyseam-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gyseam.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster GS triangle drawing (claude-titlesimd): the gy-seam build (run-gyseam-test.cmd), but',
    'rem   the GS helper threads fill triangles 8 pixels at a time (AVX2) and read 4-bit palette',
    'rem   textures (the title screen emblem layers) without the generic sampler. Same picture',
    'rem   (checked on all saved GS captures).',
    'rem   PS2X_GS_SIMD_TRI=0 (or --no-simd) turns the 8-pixel part off; PS2X_GS_T4_FAST=0 the 4-bit',
    'rem   palette part.',
    'set "PS2X_GS_SIMD_TRI="',
    'set "PS2X_GS_T4_FAST="',
    'if /i "%~1"=="--no-simd" set "PS2X_GS_SIMD_TRI=0"',
    'rem Everything below is run-gyseam-test.cmd.',
]
(game / 'run-titlesimd-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-titlesimd-test.cmd')
