# Builds ps2EntryRunner.vulkan-menusprite.exe: the rtsmooth build with this folder's GS_CPU_BACKEND.obj
# (sprite texel tables, patch_sprite.py; build_objs.cmd compiles it) and GS_FRONTEND.obj (GS thread
# draws waiting strips at fences, patch_steal.py; build_front.cmd compiles it), and writes
# run-menusprite-test.cmd on top of run-rtsmooth-test.cmd. Run from build_menusprite.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-rtsmooth' / 'rtsmooth-link.rsp').read_text()
old = f'"{work / "claude-gsbattle" / "GS_CPU_BACKEND.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "GS_CPU_BACKEND.obj"}"')
old = f'"{work / "claude-shardsplit" / "GS_FRONTEND.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "GS_FRONTEND.obj"}"')
assert rsp.count('vu-gs-rtsmooth.pgd') == 1
shutil.copyfile(game / 'vu-gs-rtsmooth.pgd', game / 'vu-gs-menusprite.pgd')
rsp = rsp.replace('vu-gs-rtsmooth.pgd', 'vu-gs-menusprite.pgd')
assert rsp.count('ps2EntryRunner.vulkan-rtsmooth.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-rtsmooth.', 'ps2EntryRunner.vulkan-menusprite.')
out = here / 'menusprite-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-menusprite.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-menusprite.exe')

base = (game / 'run-rtsmooth-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-rtsmooth.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-menusprite.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster in-game menu (claude-menusprite): run-rtsmooth-test.cmd, but textured sprites look up',
    'rem   their texel columns, rows and filter weights from tables made once per draw instead of per pixel,',
    'rem   and the GS thread draws waiting row strips itself when it must wait for the draw helpers (same',
    'rem   pixels). PS2X_GS_SPRITE_TAB=0 / PS2X_GS_FENCE_STEAL=0 turn them off; --menu-old = both off.',
    'set "PS2X_GS_SPRITE_TAB="',
    'set "PS2X_GS_FENCE_STEAL="',
    'if /i "%~1"=="--menu-old" set "PS2X_GS_SPRITE_TAB=0"',
    'if /i "%~1"=="--menu-old" set "PS2X_GS_FENCE_STEAL=0"',
    'rem Everything below is run-rtsmooth-test.cmd.',
]
(game / 'run-menusprite-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-menusprite-test.cmd')
