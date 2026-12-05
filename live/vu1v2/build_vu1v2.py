# Builds ps2EntryRunner.vulkan-vu1v2.exe: the gsfront build (run-gsfront-test.cmd) with VU1
# programs from this folder's aot_gen (s5.cpp; header vu1_aot_rt.h from this folder): the cycle budget is checked once per stretch of
# instruction pairs instead of on every pair (check points after store commits, XGKICK and at
# loop heads; handing back early is exact), the cycle counter is a local per chunk, simple
# lower ops and the FMAC fast path are inlined (lowerI / fmacI).
# Same inputs as claude-vudim. Replays identical to the vudim programs (compare.py).
# PS2X_VU1_AOT=0 still turns translation off. Run from build_vu1v2.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
includes = ['/I', str(here), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
obj = here / 'vu1v2_programs.obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(obj), str(here / 's5.cpp')], check=True)

rsp = (work / 'claude-gsfront' / 'gsfront-link.rsp').read_text()
old = '"' + str(work / 'claude-vudim' / 'vu1_aot_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-gsfront.pgd') == 1
shutil.copyfile(game / 'vu-gs-gsfront.pgd', game / 'vu-gs-vu1v2.pgd')
rsp = rsp.replace('vu-gs-gsfront.pgd', 'vu-gs-vu1v2.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gsfront.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gsfront.', 'ps2EntryRunner.vulkan-vu1v2.')
out = here / 'vu1v2-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-vu1v2.exe')
