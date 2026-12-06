# Builds ps2EntryRunner.vulkan-titletri.exe: the gyseam build (run-gyseam-test.cmd) with this folder's
# GS_CPU_BACKEND.obj (claude-gstitle's plus fast T4HH/T4HL sampling and an inlined clampU8; see
# patch_titletri.py; PS2X_GS_T4_FAST=0 turns the sampling part off). Build GS_CPU_BACKEND.obj first
# with build_bench.cmd. Run from build_titletri.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (game / 'gy-seam' / 'gyseam-link.rsp').read_text()
old_obj = str(work / 'claude-gstitle' / 'GS_CPU_BACKEND.obj')
assert rsp.count(f'"{old_obj}"') == 1, old_obj
rsp = rsp.replace(f'"{old_obj}"', f'"{here / "GS_CPU_BACKEND.obj"}"')
assert rsp.count('vu-gs-gyseam.pgd') == 1
shutil.copyfile(game / 'vu-gs-gyseam.pgd', game / 'vu-gs-titletri.pgd')
rsp = rsp.replace('vu-gs-gyseam.pgd', 'vu-gs-titletri.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gyseam.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gyseam.', 'ps2EntryRunner.vulkan-titletri.')
out = here / 'titletri-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-titletri.exe')
