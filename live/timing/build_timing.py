# Builds ps2EntryRunner.vulkan-timing.exe: the vudim build (run-vudim-test.cmd) with this folder's
# ps2_runtime_fusion.cpp and live_probe.h (claude-idleskip's; the probe also rechecks its file
# every half second of host time, from a watcher thread when no guest code runs, and has a
# "now" rule) and EeScheduler.cpp (bounded vblank debt). Run from build_timing.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
idle = work / 'claude-idleskip'

flags = (idle / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((idle / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (idle / 'idleskip-runtime.pdb', here / 'timing-runtime.pdb'),
                           (idle / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)
# EeScheduler.cpp: battle-stall's copy plus the bounded vblank debt (PS2X_VBLANK_MAX_DEBT).
# scheduler-compile.rsp = battle-stall\compile.rsp with this folder's paths.
subprocess.run(['cl', '@' + str(here / 'scheduler-compile.rsp')], cwd=game, check=True)

rsp = (work / 'claude-vudim' / 'vudim-link.rsp').read_text()
old_obj = '"' + str(idle / 'PS2_RUNTIME_FUSION.obj') + '"'
assert rsp.count(old_obj) == 1, old_obj
rsp = rsp.replace(old_obj, '"' + str(here / 'PS2_RUNTIME_FUSION.obj') + '"')
sched = '"' + str(game / 'battle-stall' / 'EeScheduler.obj') + '"'
assert rsp.count(sched) == 1, sched
rsp = rsp.replace(sched, '"' + str(here / 'EeScheduler.obj') + '"')
assert rsp.count('vu-gs-vudim.pgd') == 1
shutil.copyfile(game / 'vu-gs-vudim.pgd', game / 'vu-gs-timing.pgd')
rsp = rsp.replace('vu-gs-vudim.pgd', 'vu-gs-timing.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vudim.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vudim.', 'ps2EntryRunner.vulkan-timing.')
out = here / 'timing-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-timing.exe')
