# Builds ps2EntryRunner.vulkan-mtvu.exe: the victory2 build plus the MTVU-style
# VIF1/VU1/GIF worker thread (PS2X_MTVU=0 turns it off at run time).
#  * PS2_MEMORY.cpp       - copy of vulkan-prototype\game\PS2_MEMORY.cpp + the worker
#  * GS_FRONTEND.cpp      - copy of claude-victory\GS_FRONTEND.cpp + worker sync points
#  * ps2_runtime_fusion.cpp - copy of soul-charge\ps2_runtime_fusion.cpp, VU1 callbacks
#                           made worker-safe, F9 sync, worker shutdown
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
root = work / 'vulkan-prototype'
batched = root / 'batched'
game = root / 'game'
soul = work / 'soul-charge'

# ps2_iop.lib with the SPU2/IOP fixes (no-op when up to date).
subprocess.run(['cmake', '--build', r'C:\shc\port\out\dbg', '--config', 'Release', '--target', 'ps2_iop',
                '--', '/m:1', '/p:CL_MPCount=1', '/nodeReuse:false'], check=True)

# GS frontend: same flags as the victory2 / domremy build.
subprocess.run(['cl', '/I' + str(batched), '/I' + str(root / 'include'), '/I' + str(game),
                '@' + str(batched / 'GS_FRONTEND.rsp')], cwd=here, check=True)

# PS2 memory: same flags as vulkan-prototype\game\PS2_MEMORY.rsp (relative output/source).
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

# Runtime: same flags as soul-charge\fusion-compile.rsp, with this folder's source/output.
flags = (soul / 'fusion-compile.rsp').read_text()
for old, new in ((soul / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (soul / 'fusion.pdb', here / 'mtvu-runtime.pdb'),
                 (soul / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old)) == 1, old
    flags = flags.replace(str(old), str(new))
response = here / 'runtime-compile.rsp'
response.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{response}'], cwd=game, check=True)

options = (soul / 'fusion-link.rsp').read_text()
for old, new in ((work / 'domremy' / 'GS_FRONTEND.obj', here / 'GS_FRONTEND.obj'),
                 (game / 'PS2_MEMORY.obj', here / 'PS2_MEMORY.obj'),
                 (soul / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj')):
    assert options.count(str(old)) == 1, old
    options = options.replace(str(old), str(new))
assert options.count('vu-gs-fusion.pgd') == 1
shutil.copyfile(game / 'vu-gs-fusion.pgd', game / 'vu-gs-mtvu.pgd')
options = options.replace('vu-gs-fusion.pgd', 'vu-gs-mtvu.pgd')
assert options.count('ps2EntryRunner.vulkan-fusion.') >= 1
options = options.replace('ps2EntryRunner.vulkan-fusion.', 'ps2EntryRunner.vulkan-mtvu.')
response = here / 'mtvu-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-mtvu.exe')
