# Builds ps2EntryRunner.vulkan-eetimer.exe: the idleskip build (exitloop runtime + vblank-wait
# idle skip + pad script) with this folder's PS2_MEMORY.cpp (claude-capture's plus EE timer
# batching, PS2X_EE_TIMER_BATCH=0 turns it off). Run from build_eetimer.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

rsp = (work / 'claude-idleskip' / 'idleskip-link.rsp').read_text()
old_obj = str(work / 'claude-capture' / 'PS2_MEMORY.obj')
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, str(here / 'PS2_MEMORY.obj'))
assert rsp.count('vu-gs-idleskip.pgd') == 1
shutil.copyfile(game / 'vu-gs-idleskip.pgd', game / 'vu-gs-eetimer.pgd')
rsp = rsp.replace('vu-gs-idleskip.pgd', 'vu-gs-eetimer.pgd')
assert rsp.count('ps2EntryRunner.vulkan-idleskip.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-idleskip.', 'ps2EntryRunner.vulkan-eetimer.')
out = here / 'eetimer-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-eetimer.exe')
