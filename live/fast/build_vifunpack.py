# Builds ps2EntryRunner.vulkan-vifunpack.exe: the eetimer build (exitloop runtime + vblank-wait
# idle skip + pad script + EE timer batching) plus this folder's ps2_vif1_interpreter.obj, compiled
# from ps2_vif1_interpreter.cpp (port src/lib copy with a faster UNPACK lane loop,
# PS2X_VIF_UNPACK_FAST=0 turns it off). The object is linked ahead of ps2_runtime.lib so it
# replaces the library's copy. Build claude-eetimer first. Run from build_vifunpack.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'

flags = (vuaot / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((vuaot / 'game-obj' / 'PS2_RUNTIME_FUSION.obj', here / 'ps2_vif1_interpreter.obj'),
                           (vuaot / 'game-obj' / 'vuaot-runtime.pdb', here / 'vifunpack.pdb'),
                           (vuaot / 'ps2_runtime_fusion.cpp', here / 'ps2_vif1_interpreter.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
flags = f'/I"{here}" ' + flags
vif_rsp = here / 'vif-compile.rsp'
vif_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{vif_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-eetimer' / 'eetimer-link.rsp').read_text()
lib = '"C:\shc\port\out\dbg\ps2xRuntime\Release\ps2_runtime.lib"'
assert rsp.count(lib) == 1, lib
rsp = rsp.replace(lib, f'"{here / "ps2_vif1_interpreter.obj"}" {lib}')
assert rsp.count('vu-gs-eetimer.pgd') == 1
shutil.copyfile(game / 'vu-gs-eetimer.pgd', game / 'vu-gs-vifunpack.pgd')
rsp = rsp.replace('vu-gs-eetimer.pgd', 'vu-gs-vifunpack.pgd')
assert rsp.count('ps2EntryRunner.vulkan-eetimer.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-eetimer.', 'ps2EntryRunner.vulkan-vifunpack.')
out = here / 'vifunpack-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-vifunpack.exe')
