# Builds ps2EntryRunner.vulkan-idle2.exe: the sndtimer build (run-sndtimer-test.cmd) plus
# idle2_main.obj (made by patch_idle2.py): the frame loop's flip-pending wait at 0x40A2D0 credits
# PS2X_SHC_IDLE_SKIP2 EE cycles per pass (default 16384; 0 = off). Build claude-sndtimer first.
# Run from build_idle2.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rt = Path('C:/shc/port/ps2xRuntime')
build = Path('C:/shc/port/out/dbg')

# Same flags as the runtime objects (PS2_MEMORY.rsp), for this file.
flags = (game / 'PS2_MEMORY.rsp').read_text()
for old, new in (('/FoPS2_MEMORY.obj', '/Foidle2_main.obj'), ('/FdPS2_MEMORY.pdb', '/Fdidle2_main.pdb')):
    assert flags.count(old) == 1, old
    flags = flags.replace(old, new)
assert flags.rstrip().endswith('PS2_MEMORY.cpp')
flags = flags.rstrip()[:-len('PS2_MEMORY.cpp')] + 'idle2_main.cpp'
(here / 'idle2-compile.rsp').write_text(flags, encoding='ascii')
subprocess.run(['cl', '@' + str(here / 'idle2-compile.rsp')], cwd=here, check=True)

rsp = (work / 'claude-sndtimer' / 'sndtimer-link.rsp').read_text()
anchor = str(work / 'claude-syncpath' / 'syncpath_nowait.obj')
assert rsp.count(anchor) == 1, anchor
rsp = rsp.replace(anchor, anchor + '" "' + str(here / 'idle2_main.obj'))
assert rsp.count('vu-gs-sndtimer.pgd') == 1
shutil.copyfile(game / 'vu-gs-sndtimer.pgd', game / 'vu-gs-idle2.pgd')
rsp = rsp.replace('vu-gs-sndtimer.pgd', 'vu-gs-idle2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-sndtimer.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-sndtimer.', 'ps2EntryRunner.vulkan-idle2.')
out = here / 'idle2-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-idle2.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-idle2.exe')
