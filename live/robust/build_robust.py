# Compiles this folder's four patched objects (patch_robust.py); does not link.
#   PS2_RUNTIME_FUSION.obj  replaces claude-safety\PS2_RUNTIME_FUSION.obj
#   LibC.obj                replaces claude-safety\LibC.obj
#   ps2_pad.obj             replaces claude-stickfix\ps2_pad.obj
#   gpu_replay.obj          replaces vulkan-prototype\batched\gpu_replay.obj
# Each is compiled with the flags of the object it replaces (response file with the paths swapped).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
batched = work / 'vulkan-prototype' / 'batched'
stubs = Path(r'C:\shc\port\ps2xRuntime\src\lib\Kernel\Stubs')
safety = work / 'claude-safety'
stick = work / 'claude-stickfix'
subprocess.run([sys.executable, '-I', str(here / 'patch_robust.py')], check=True)
shutil.copyfile(work / 'claude-heaphint' / 'live_probe.h', here / 'live_probe.h')


def compile_one(base, pairs, cwd, name):
    rsp = base.read_text()
    for a, b in pairs:
        assert rsp.count(str(a)) == 1, a
        rsp = rsp.replace(str(a), str(b))
    out = here / f'{name}-compile.rsp'
    out.write_text(rsp)
    subprocess.run(['cl', f'@{out}'], check=True, cwd=cwd)


compile_one(safety / 'runtime-compile.rsp',
            ((safety / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
             (safety / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
             (safety / 'safety-runtime.pdb', here / 'robust-runtime.pdb')), game, 'runtime')
compile_one(safety / 'LibC-compile.rsp',
            ((safety / 'LibC.obj', here / 'LibC.obj'), (safety / 'LibC.cpp', here / 'LibC.cpp'),
             (work / 'claude-discswap' / 'CD.pdb', here / 'robust-stubs.pdb')), stubs, 'LibC')
compile_one(stick / 'pad-compile.rsp',
            ((stick / 'ps2_pad.obj', here / 'ps2_pad.obj'), (stick / 'ps2_pad.cpp', here / 'ps2_pad.cpp'),
             (stick / 'stickfix-pad.pdb', here / 'robust-pad.pdb')), game, 'pad')

# gpu_replay.cpp: the flags of vulkan-prototype\batched\build.py (run there).
common = ['/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/I../include', '/I../game',
          '/IC:/shc/port/ps2xRuntime/include', '/IC:/shc/port/ps2xRuntime/src/lib/Kernel',
          '/IC:/shc/port/ps2xIOP/include', '/IC:/shc/port/out/dbg/_deps/raylib-src/src']
# Its own folder first, as when the source was there (game has an older gpu_replay.h).
subprocess.run(['cl', *common[:6], f'/I{batched}', *common[6:], f'/Fo{here / "gpu_replay.obj"}', str(here / 'gpu_replay.cpp')],
               check=True, cwd=batched)
print('Compiled', ', '.join(str(here / n) for n in ('PS2_RUNTIME_FUSION.obj', 'LibC.obj', 'ps2_pad.obj', 'gpu_replay.obj')))
