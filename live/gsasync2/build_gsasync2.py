# Builds ps2EntryRunner.vulkan-gsasync2.exe: the spellstall build (run-spellstall-test.cmd) with this
# folder's GS_FRONTEND.obj (claude-gsfast's asynchronous GS frontend, strips matched to the current
# rasteriser's band height by patch_gsasync2.py) instead of claude-mtvu's. PS2X_GS_ASYNC=0 = the old
# synchronous path. Build GS_FRONTEND.obj first (build_front.cmd). Run from build_gsasync2.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-spellstall' / 'spellstall-link.rsp').read_text()
old = '"' + str(work / 'claude-mtvu' / 'GS_FRONTEND.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'GS_FRONTEND.obj') + '"')
assert rsp.count('vu-gs-spellstall.pgd') == 1
shutil.copyfile(game / 'vu-gs-spellstall.pgd', game / 'vu-gs-gsasync2.pgd')
rsp = rsp.replace('vu-gs-spellstall.pgd', 'vu-gs-gsasync2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-spellstall.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-spellstall.', 'ps2EntryRunner.vulkan-gsasync2.')
out = here / 'gsasync2-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-gsasync2.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-gsasync2.exe')
