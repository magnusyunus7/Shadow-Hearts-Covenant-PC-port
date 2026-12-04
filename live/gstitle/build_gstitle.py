# Builds ps2EntryRunner.vulkan-gstitle.exe: the vifunpack build (run-fast-test.cmd) with this
# folder's GS_CPU_BACKEND.obj (claude-gsraster's plus: parallel row writes for large
# T8H/T4HL/T4HH uploads and inline palette-alpha texture reads, PS2X_GS_TITLE_FAST=0 turns
# them off; interlaced field mode shown with all lines, PS2X_PRESENT_FIELDS=1 = old per-field
# lines). Build GS_CPU_BACKEND.obj first with build_bench.cmd (EXTRA_CL=/arch:AVX2).
# Run from build_gstitle.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-vifunpack' / 'vifunpack-link.rsp').read_text()
old_obj = str(work / 'claude-gsraster' / 'GS_CPU_BACKEND.obj')
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, str(here / 'GS_CPU_BACKEND.obj'))
assert rsp.count('vu-gs-vifunpack.pgd') == 1
shutil.copyfile(game / 'vu-gs-vifunpack.pgd', game / 'vu-gs-gstitle.pgd')
rsp = rsp.replace('vu-gs-vifunpack.pgd', 'vu-gs-gstitle.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vifunpack.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vifunpack.', 'ps2EntryRunner.vulkan-gstitle.')
out = here / 'gstitle-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-gstitle.exe')
