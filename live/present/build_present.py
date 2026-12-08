# Builds ps2EntryRunner.vulkan-present.exe: the menusprite build with this folder's GS_FRONTEND.obj
# (presentation does not wait for the GS state lock while the GS feeder sleeps holding it,
# patch_present.py; build_front.cmd compiles it), and writes run-present-test.cmd on top of
# run-menusprite-test.cmd. Run from build_present.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-menusprite' / 'menusprite-link.rsp').read_text()
old = f'"{work / "claude-menusprite" / "GS_FRONTEND.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "GS_FRONTEND.obj"}"')
assert rsp.count('vu-gs-menusprite.pgd') == 1
shutil.copyfile(game / 'vu-gs-menusprite.pgd', game / 'vu-gs-present.pgd')
rsp = rsp.replace('vu-gs-menusprite.pgd', 'vu-gs-present.pgd')
assert rsp.count('ps2EntryRunner.vulkan-menusprite.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-menusprite.', 'ps2EntryRunner.vulkan-present.')
out = here / 'present-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-present.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-present.exe')

base = (game / 'run-menusprite-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-menusprite.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-present.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Smoother busy menus (claude-present): run-menusprite-test.cmd, but the screen no longer waits for',
    'rem   the GS state lock while the thread feeding the GS sleeps holding it (the game drew ~45 frames per',
    'rem   second in the save-point menu, only ~10 reached the screen). PS2X_PRESENT_NOWAIT=0 or',
    'rem   --present-old = old.',
    'set "PS2X_PRESENT_NOWAIT="',
    'if /i "%~1"=="--present-old" set "PS2X_PRESENT_NOWAIT=0"',
    'rem Everything below is run-menusprite-test.cmd.',
]
(game / 'run-present-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-present-test.cmd')
