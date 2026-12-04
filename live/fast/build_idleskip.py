# Builds ps2EntryRunner.vulkan-idleskip.exe: the exitloop build with this folder's
# ps2_runtime_fusion.cpp (exitloop runtime + idle skip in the 0x40A21C vblank wait,
# PS2X_SHC_IDLE_SKIP) and claude-padscript's ps2_pad.obj. Run from build_idleskip.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'

flags = (vuaot / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((vuaot / 'game-obj' / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (vuaot / 'game-obj' / 'vuaot-runtime.pdb', here / 'idleskip-runtime.pdb'),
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
lib = '"C:\shc\port\out\dbg\ps2xRuntime\Release\ps2_runtime.lib"'
assert rsp.count(lib) == 1
rsp = rsp.replace(lib, f'"{work / "claude-padscript" / "ps2_pad.obj"}" {lib}')
assert rsp.count('vu-gs-audio.pgd') == 1
shutil.copyfile(game / 'vu-gs-audio.pgd', game / 'vu-gs-idleskip.pgd')
rsp = rsp.replace('vu-gs-audio.pgd', 'vu-gs-idleskip.pgd')
assert rsp.count('ps2EntryRunner.vulkan-audio.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-audio.', 'ps2EntryRunner.vulkan-idleskip.')
out = here / 'idleskip-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-idleskip.exe')
