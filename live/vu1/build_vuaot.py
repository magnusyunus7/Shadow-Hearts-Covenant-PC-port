# Builds ps2EntryRunner.vulkan-vuaot.exe: the vufast game build with the VU1 core from
# claude-vuaot\vu_core.cpp plus the translated VU1 programs (vu1_aot_programs.cpp).
# Everything else is linked from the same objects as ps2EntryRunner.vulkan-mtvu.exe.
#   PS2X_VU1_AOT=0       -> translated programs off (same as the vufast build)
#   PS2X_VU1_AOT_DUMP=1  -> write VU1 programs that have no translation to vu1-aot-missing.bin
#   PS2X_VU1_FAST=0      -> original queued VU1 register model (also turns translation off)
#   PS2X_MTVU=0          -> VU1 back on the game thread
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
mtvu = work / 'claude-mtvu'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
obj = here / 'game-obj'
obj.mkdir(exist_ok=True)

includes = ['/I', str(here), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
common = ['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20']
# Same flags as domremy\sticky\build.cmd (the live vu_core.obj).
subprocess.run(common + ['/GL'] + includes + [f'/Fo{obj}\\', str(here / 'vu_core.cpp')], check=True)
# The generated programs: no /GL (link-time code generation of this file is very slow).
subprocess.run(common + ['/bigobj'] + includes + [f'/Fo{obj}\\', str(here / 'vu1_aot_programs.cpp')], check=True)

# Runtime: claude-mtvu's ps2_runtime_fusion.cpp plus the generalized attack recovery
# (Yuri's normal attack stall). Same flags as claude-mtvu\runtime-compile.rsp.
flags = (mtvu / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((mtvu / 'PS2_RUNTIME_FUSION.obj', obj / 'PS2_RUNTIME_FUSION.obj'),
                           (mtvu / 'mtvu-runtime.pdb', obj / 'vuaot-runtime.pdb'),
                           (mtvu / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)

# PS2 memory: claude-mtvu's PS2_MEMORY.cpp plus GS_CSR REV/ID reads like a retail console
# (mem\PS2_MEMORY.cpp; PS2X_GS_CSR_REV=0 turns it off). Same flags as claude-mtvu's build.
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here / 'mem', check=True)

options = (mtvu / 'mtvu-link.rsp').read_text()
old_memory = f'"{mtvu / "PS2_MEMORY.obj"}"'
assert options.count(old_memory) == 1, old_memory
options = options.replace(old_memory, f'"{here / "mem" / "PS2_MEMORY.obj"}"')
old_runtime = f'"{mtvu / "PS2_RUNTIME_FUSION.obj"}"'
assert options.count(old_runtime) == 1, old_runtime
options = options.replace(old_runtime, f'"{obj / "PS2_RUNTIME_FUSION.obj"}"')
old_core = work / 'domremy' / 'sticky' / 'vu_core.obj'
quoted = f'"{old_core}"'
assert options.count(quoted) == 1, old_core
options = options.replace(quoted, f'"{obj / "vu_core.obj"}" "{obj / "vu1_aot_programs.obj"}"')
assert options.count('vu-gs-mtvu.pgd') == 1
shutil.copyfile(game / 'vu-gs-mtvu.pgd', game / 'vu-gs-vuaot.pgd')
options = options.replace('vu-gs-mtvu.pgd', 'vu-gs-vuaot.pgd')
assert options.count('ps2EntryRunner.vulkan-mtvu.') >= 1
options = options.replace('ps2EntryRunner.vulkan-mtvu.', 'ps2EntryRunner.vulkan-vuaot.')
response = here / 'vuaot-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], cwd=game, check=True)
# Keep a copy of every build's map, named by the exe's timestamp, so a profile taken
# with this exe can still be symbolized after later rebuilds (see prof_report.py).
exe = game / 'ps2EntryRunner.vulkan-vuaot.exe'
maps = here / 'maps'
maps.mkdir(exist_ok=True)
import time
stamp = time.strftime('%Y%m%d-%H%M%S', time.localtime(exe.stat().st_mtime))
shutil.copyfile(game / 'ps2EntryRunner.vulkan-vuaot.map', maps / f'vuaot-{stamp}.map')
print('Built', exe, 'map saved as', maps / f'vuaot-{stamp}.map')
