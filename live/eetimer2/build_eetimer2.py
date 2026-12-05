# Builds ps2EntryRunner.vulkan-eetimer2.exe: the idle2 build (run-idle2-test.cmd) with this folder's
# PS2_MEMORY.obj (claude-gsfront's PS2_MEMORY.cpp plus patch_eetimer2.py: exact, faster EE timer
# update at every checkpoint; PS2X_EE_TIMER_FAST=0 = old code). Build claude-idle2 first.
# Run from build_eetimer2.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

rsp = (work / 'claude-idle2' / 'idle2-link.rsp').read_text()
old = '"' + str(work / 'claude-gsfront' / 'PS2_MEMORY.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_MEMORY.obj') + '"')
assert rsp.count('vu-gs-idle2.pgd') == 1
shutil.copyfile(game / 'vu-gs-idle2.pgd', game / 'vu-gs-eetimer2.pgd')
rsp = rsp.replace('vu-gs-idle2.pgd', 'vu-gs-eetimer2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-idle2.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-idle2.', 'ps2EntryRunner.vulkan-eetimer2.')
out = here / 'eetimer2-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-eetimer2.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-eetimer2.exe')
