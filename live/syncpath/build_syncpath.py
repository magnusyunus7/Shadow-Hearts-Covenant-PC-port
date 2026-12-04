# Builds ps2EntryRunner.vulkan-syncpath.exe: the shatterfix build (live vuaot build + shatter fix +
# F9 flip history) plus syncpath_nowait.obj (sceGsSyncPath(0) no longer drains the VU1 worker;
# PS2X_SHC_SYNCPATH_NOWAIT=0 = off). Build claude-shatterfix first. Run from build_syncpath.cmd.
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
                'syncpath_nowait.cpp'], cwd=here, check=True)

rsp = (work / 'claude-shatterfix' / 'shatterfix-link.rsp').read_text()
shatter_obj = str(work / 'claude-shatterfix' / 'shatter_signal.obj')
assert rsp.count(shatter_obj) == 1, shatter_obj
rsp = rsp.replace(shatter_obj, shatter_obj + '"\n"' + str(here / 'syncpath_nowait.obj'))
assert rsp.count('vu-gs-shatterfix.pgd') == 1
shutil.copyfile(game / 'vu-gs-shatterfix.pgd', game / 'vu-gs-syncpath.pgd')
rsp = rsp.replace('vu-gs-shatterfix.pgd', 'vu-gs-syncpath.pgd')
assert rsp.count('ps2EntryRunner.vulkan-shatterfix.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-shatterfix.', 'ps2EntryRunner.vulkan-syncpath.')
out = here / 'syncpath-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-syncpath.exe')
