# Builds ps2EntryRunner.vulkan-vsyncsnap.exe: the titlesimd build with this folder's GS_FRONTEND.obj
# (three VBlank snapshot buffers, see patch_vsyncsnap.py; PS2X_GS_SNAP_SLOTS=0 turns them off), and
# writes run-vsyncsnap-test.cmd next to it. Build GS_FRONTEND.obj first with build_front.cmd. Run from
# build_vsyncsnap.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
old_obj = str(work / 'claude-gsasync2' / 'GS_FRONTEND.obj')
assert rsp.count(f'"{old_obj}"') == 1, old_obj
rsp = rsp.replace(f'"{old_obj}"', f'"{here / "GS_FRONTEND.obj"}"')
assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-vsyncsnap.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-vsyncsnap.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-vsyncsnap.')
out = here / 'vsyncsnap-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-vsyncsnap.exe')

# Launcher: a header for this build, then run-titlesimd-test.cmd with the runner override changed.
base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vsyncsnap.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem VBlank snapshot buffers (claude-vsyncsnap): the titlesimd build (run-titlesimd-test.cmd), but',
    'rem   the copy of VRAM that the window shows goes into one of three buffers, so the GS thread no',
    'rem   longer waits while the window thread converts the previous frame, and the copy is split',
    'rem   over several threads. Same pictures.',
    'rem   PS2X_GS_SNAP_SLOTS=0 (or --no-snap) = the old single buffer; PS2X_GS_SNAP_PAR=0 = one-thread copy.',
    'set "PS2X_GS_SNAP_SLOTS="',
    'set "PS2X_GS_SNAP_PAR="',
    'if /i "%~1"=="--no-snap" set "PS2X_GS_SNAP_SLOTS=0"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-vsyncsnap-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-vsyncsnap-test.cmd')
