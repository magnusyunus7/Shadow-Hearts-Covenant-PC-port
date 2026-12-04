# Builds ps2EntryRunner.vulkan-gsraster.exe: the syncpath build (run-syncpath-test.cmd) with this
# folder's GS_CPU_BACKEND.obj (fast rasteriser paths; PS2X_GS_FASTRAST=0 = old paths) in place of
# vulkan-prototype\game\GS_CPU_BACKEND.obj. Build claude-syncpath first and GS_CPU_BACKEND.obj
# with build_bench.cmd (EXTRA_CL=/arch:AVX2). Run from build_gsraster.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-syncpath' / 'syncpath-link.rsp').read_text()
old_obj = str(game / 'GS_CPU_BACKEND.obj')
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, str(here / 'GS_CPU_BACKEND.obj'))
assert rsp.count('vu-gs-syncpath.pgd') == 1
shutil.copyfile(game / 'vu-gs-syncpath.pgd', game / 'vu-gs-gsraster.pgd')
rsp = rsp.replace('vu-gs-syncpath.pgd', 'vu-gs-gsraster.pgd')
assert rsp.count('ps2EntryRunner.vulkan-syncpath.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-syncpath.', 'ps2EntryRunner.vulkan-gsraster.')
out = here / 'gsraster-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-gsraster.exe')
