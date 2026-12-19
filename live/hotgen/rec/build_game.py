# test build: records the inputs of the re-translated functions (hot_swap.cpp here)
# build_game.py: ps2EntryRunner.vulkan-presfast.exe = the ownsplit build with this folder's GS_CPU_BACKEND.obj and GS_FRONTEND.obj (patch_pres.py, build.py),
# with run-presfast-test.cmd / run-presfast-disc2.cmd. Run: run.cmd build_game.py
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent.parent
game = work / 'vulkan-prototype' / 'game'
base, name = 'presfast', 'hotrec'
rsp = (work / 'claude-presfast' / 'presfast-link.rsp').read_text()
anchor = str(work / 'claude-hotgen' / 'obj' / 'hot_swap.obj'); assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, str(here / 'hot_swap.obj'))
assert rsp.count(f'vu-gs-{base}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{base}.') >= 3
shutil.copyfile(game / f'vu-gs-{base}.pgd', game / f'vu-gs-{name}.pgd')
rsp = rsp.replace(f'vu-gs-{base}.pgd', f'vu-gs-{name}.pgd').replace(f'ps2EntryRunner.vulkan-{base}.', f'ps2EntryRunner.vulkan-{name}.')
out = here / f'{name}-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
src = (game / f'run-{base}-test.cmd').read_bytes().decode('ascii')
old = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base}.exe"'
assert src.count(old) == 1
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
