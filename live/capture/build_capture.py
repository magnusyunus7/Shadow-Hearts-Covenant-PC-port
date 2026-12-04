# Builds ps2EntryRunner.vulkan-capture.exe: the live vuaot build with this folder's
# PS2_MEMORY.cpp (F9 keeps the last PS2X_GSDUMP_HISTORY display flips; 2 = old behaviour).
# Run from a VS x64 developer prompt (build_capture.cmd does that).
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

rsp = (work / 'claude-vuaot' / 'vuaot-link.rsp').read_text()
old_obj = str(work / 'claude-vuaot' / 'mem' / 'PS2_MEMORY.obj')
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, str(here / 'PS2_MEMORY.obj'))
assert rsp.count('vu-gs-vuaot.pgd') == 1
shutil.copyfile(game / 'vu-gs-vuaot.pgd', game / 'vu-gs-capture.pgd')
rsp = rsp.replace('vu-gs-vuaot.pgd', 'vu-gs-capture.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vuaot.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vuaot.', 'ps2EntryRunner.vulkan-capture.')
out = here / 'capture-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-capture.exe')
