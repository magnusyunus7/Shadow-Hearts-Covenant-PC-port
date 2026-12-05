# Builds ps2EntryRunner.vulkan-gsfront.exe: the timing build (run-timing-test.cmd) with a GS
# front thread. The MTVU worker no longer runs GS::processGIFPacket itself; it queues the GIF
# packets (and the VSync marks, flip-history snapshots and HLE GS register writes between
# them) for one more thread that runs them in the same order. PS2X_GSFRONT=0 turns it off.
# PS2_MEMORY.cpp = claude-eetimer's plus the GsFront class; ps2_runtime_fusion.cpp and
# live_probe.h = claude-timing's, with the arbiter's packet function routed through it.
# Run from build_gsfront.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
timing = work / 'claude-timing'

subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

flags = (timing / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((timing / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (timing / 'timing-runtime.pdb', here / 'gsfront-runtime.pdb'),
                           (timing / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)

rsp = (timing / 'timing-link.rsp').read_text()
for old_obj, new_obj in ((timing / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                         (work / 'claude-eetimer' / 'PS2_MEMORY.obj', here / 'PS2_MEMORY.obj')):
    old = '"' + str(old_obj) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(new_obj) + '"')
assert rsp.count('vu-gs-timing.pgd') == 1
shutil.copyfile(game / 'vu-gs-timing.pgd', game / 'vu-gs-gsfront.pgd')
rsp = rsp.replace('vu-gs-timing.pgd', 'vu-gs-gsfront.pgd')
assert rsp.count('ps2EntryRunner.vulkan-timing.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-timing.', 'ps2EntryRunner.vulkan-gsfront.')
out = here / 'gsfront-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-gsfront.exe')
