# Builds ps2EntryRunner.vulkan-vuaot-trace.exe: the vuaot build plus trace_hook.cpp
# (PS2X_FNHOOK=1: F7 records which game functions run). Uses the objects build_vuaot.py made.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
game = here.parent / 'vulkan-prototype' / 'game'
obj = here / 'game-obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/Fo' + str(obj) + chr(92),
                str(here / 'trace_hook.cpp')], check=True)
options = (here / 'vuaot-link.rsp').read_text()
w = lambda p: str(p).replace('/', chr(92))  # the rsp spells paths with backslashes
core = f'"{w(obj / "vu1_aot_programs.obj")}"'
assert options.count(core) == 1
options = options.replace(core, f'{core} "{w(obj / "trace_hook.obj")}"')
shutil.copyfile(game / 'vu-gs-vuaot.pgd', game / 'vu-gs-vuaot-trace.pgd')
options = options.replace('vu-gs-vuaot.pgd', 'vu-gs-vuaot-trace.pgd')
options = options.replace('ps2EntryRunner.vulkan-vuaot.', 'ps2EntryRunner.vulkan-vuaot-trace.')
rsp = here / 'vuaot-trace-link.rsp'
rsp.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{rsp}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-vuaot-trace.exe')
