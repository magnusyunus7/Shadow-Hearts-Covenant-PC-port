# Builds ps2EntryRunner.vulkan-vudim.exe: the lantern build (gstitle + FIELD entry 0x514320) with
# two more translated VU1 programs, dumped in the dark area after the lantern
# (vu1-aot-dim.bin, PS2X_VU1_AOT_DUMP). Entry 0x1e8 there is a different program from the ones
# already translated, so it ran in the interpreter (about 9.4 s of VU1 time per 10 s).
# vu1_aot_programs.cpp = aot_gen.exe --jr=8d0,1100 over domremy-vu1.bin, battle-vu1.bin,
# research\vu1-collapse.bin, vu1-aot-missing.bin and vu1-aot-dim.bin (see build_vudim.cmd).
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
includes = ['/I', str(vuaot), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
# Same flags as claude-vuaot\build_vuaot.py uses for the generated programs.
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(here) + '\\', str(here / 'vu1_aot_programs.cpp')], check=True)

rsp = (game / 'lantern-entry' / 'lantern-link.rsp').read_text()
old = '"' + str(vuaot / 'game-obj' / 'vu1_aot_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'vu1_aot_programs.obj') + '"')
assert rsp.count('vu-gs-lantern.pgd') == 1
shutil.copyfile(game / 'vu-gs-lantern.pgd', game / 'vu-gs-vudim.pgd')
rsp = rsp.replace('vu-gs-lantern.pgd', 'vu-gs-vudim.pgd')
assert rsp.count('ps2EntryRunner.vulkan-lantern.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-lantern.', 'ps2EntryRunner.vulkan-vudim.')
out = here / 'vudim-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-vudim.exe')
