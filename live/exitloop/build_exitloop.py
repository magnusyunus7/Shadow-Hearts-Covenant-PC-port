# Builds ps2EntryRunner.vulkan-exitloop.exe: the audio build (run-audio-test.cmd) with this
# folder's ps2_runtime_fusion.cpp (claude-vuaot's runtime plus field trigger-zone logging,
# PS2X_ZONE_LOG=1). Run from build_exitloop.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'

flags = (vuaot / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((vuaot / 'game-obj' / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (vuaot / 'game-obj' / 'vuaot-runtime.pdb', here / 'exitloop-runtime.pdb'),
                           (vuaot / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-audio' / 'audio-link.rsp').read_text()
old_obj = f'"{vuaot / "game-obj" / "PS2_RUNTIME_FUSION.obj"}"'
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, f'"{here / "PS2_RUNTIME_FUSION.obj"}"')
assert rsp.count('vu-gs-audio.pgd') == 1
shutil.copyfile(game / 'vu-gs-audio.pgd', game / 'vu-gs-exitloop.pgd')
rsp = rsp.replace('vu-gs-audio.pgd', 'vu-gs-exitloop.pgd')
assert rsp.count('ps2EntryRunner.vulkan-audio.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-audio.', 'ps2EntryRunner.vulkan-exitloop.')
out = here / 'exitloop-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-exitloop.exe')
