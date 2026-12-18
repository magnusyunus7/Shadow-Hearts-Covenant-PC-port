# build_game.py: links the albumfix build with this folder's GS_CPU_BACKEND.obj as ps2EntryRunner.vulkan-tri16.exe,
# with run-tri16-test.cmd / run-tri16-disc2.cmd. Run from build_game.cmd (after build.cmd made the obj).
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
name = 'tri16'
rsp = (work / 'claude-albumfix' / 'albumfix-link.rsp').read_text()
old = '"' + str(work / 'claude-ownz' / 'GS_CPU_BACKEND.obj') + '"'
assert rsp.count(old) == 1, 'ownz GS_CPU_BACKEND.obj not in the albumfix link'
rsp = rsp.replace(old, '"' + str(here / 'GS_CPU_BACKEND.obj') + '"')
shutil.copyfile(game / 'vu-gs-albumfix.pgd', game / f'vu-gs-{name}.pgd')
rsp = rsp.replace('vu-gs-albumfix.pgd', f'vu-gs-{name}.pgd').replace('ps2EntryRunner.vulkan-albumfix.', f'ps2EntryRunner.vulkan-{name}.')
(here / f'{name}-link.rsp').write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{here / (name + "-link.rsp")}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
src = (game / 'run-albumfix-test.cmd').read_bytes().decode('ascii')
old = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-albumfix.exe"'
assert src.count(old) == 1
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
