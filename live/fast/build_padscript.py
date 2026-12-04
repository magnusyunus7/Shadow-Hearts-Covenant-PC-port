# Builds ps2EntryRunner.vulkan-padscript.exe: the exitloop build (run-exitloop-test.cmd) plus this
# folder's ps2_pad.obj, compiled from ps2_pad.cpp (port src/lib/ps2_pad.cpp + pad_script.h:
# PS2X_PAD_SCRIPT=<file> presses scripted buttons, the file is reread when it changes). The object
# is linked ahead of ps2_runtime.lib so it replaces the library's copy. Build claude-exitloop first.
# Run from build_padscript.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
exitloop = work / 'claude-exitloop'

flags = (vuaot / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((vuaot / 'game-obj' / 'PS2_RUNTIME_FUSION.obj', here / 'ps2_pad.obj'),
                           (vuaot / 'game-obj' / 'vuaot-runtime.pdb', here / 'padscript-pad.pdb'),
                           (vuaot / 'ps2_runtime_fusion.cpp', here / 'ps2_pad.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
flags = f'/I"{here}" ' + flags
pad_rsp = here / 'pad-compile.rsp'
pad_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{pad_rsp}'], cwd=game, check=True)

rsp = (exitloop / 'exitloop-link.rsp').read_text()
lib = '"C:\shc\port\out\dbg\ps2xRuntime\Release\ps2_runtime.lib"'
assert rsp.count(lib) == 1, lib
rsp = rsp.replace(lib, f'"{here / "ps2_pad.obj"}" {lib}')
assert rsp.count('vu-gs-exitloop.pgd') == 1
shutil.copyfile(game / 'vu-gs-exitloop.pgd', game / 'vu-gs-padscript.pgd')
rsp = rsp.replace('vu-gs-exitloop.pgd', 'vu-gs-padscript.pgd')
assert rsp.count('ps2EntryRunner.vulkan-exitloop.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-exitloop.', 'ps2EntryRunner.vulkan-padscript.')
out = here / 'padscript-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-padscript.exe')
