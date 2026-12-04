# Builds ps2EntryRunner.vulkan-shatterfix.exe: the live vuaot build plus
#  - shatter_signal.obj (battle-ready signal fix for the glass-shatter effect; PS2X_SHC_SHATTER_SIGNAL=0 = off)
#  - claude-capture's PS2_MEMORY.obj (F9 keeps the last PS2X_GSDUMP_HISTORY flips)
# Run from a VS x64 developer prompt (build_shatterfix.cmd does that).
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rt = Path('C:/shc/port/ps2xRuntime')
build = Path('C:/shc/port/out/dbg')

subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/DNOMINMAX',
                '/I' + str(rt / 'include'), '/I' + str(rt / 'src' / 'lib' / 'Kernel'),
                '/I' + str(Path('C:/shc/port/ps2xIOP/include')), '/I' + str(build / '_deps' / 'raylib-src' / 'src'),
                'shatter_signal.cpp'], cwd=here, check=True)

rsp = (work / 'claude-vuaot' / 'vuaot-link.rsp').read_text()
old_mem = str(work / 'claude-vuaot' / 'mem' / 'PS2_MEMORY.obj')
assert rsp.count(old_mem) == 1, old_mem
rsp = rsp.replace(old_mem, str(work / 'claude-capture' / 'PS2_MEMORY.obj') + '"\n"' + str(here / 'shatter_signal.obj'))
assert rsp.count('vu-gs-vuaot.pgd') == 1
shutil.copyfile(game / 'vu-gs-vuaot.pgd', game / 'vu-gs-shatterfix.pgd')
rsp = rsp.replace('vu-gs-vuaot.pgd', 'vu-gs-shatterfix.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vuaot.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vuaot.', 'ps2EntryRunner.vulkan-shatterfix.')
out = here / 'shatterfix-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-shatterfix.exe')
