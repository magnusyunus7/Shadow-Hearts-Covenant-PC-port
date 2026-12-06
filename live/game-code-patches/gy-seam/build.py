# Builds ps2EntryRunner.vulkan-gyseam.exe: the gy-entry build (run-gyentry-test.cmd) with the floor
# seam tolerance in the FIELD point-in-triangle test sub_00505850 (unity unit 818); see
# seam_patch.py. PS2X_GY_SEAM=0 turns the tolerance off at run time.
from pathlib import Path
import re
import shutil
import subprocess

import seam_patch

patch = Path(__file__).resolve().parent
game = patch.parent
work = game.parent.parent
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
unity = build / 'CMakeFiles/ps2EntryRunner.dir/Unity'
command_log = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in command_log.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')
runner = Path('C:/shc/port/ps2xRuntime/src/runner')
name = 'zz_ovl_FIELD_sub_00505850_0x505850.cpp'
src = (runner / name).read_text()
src = src.replace('#include "zz_ovl_FIELD_functions.h"',
                  f'#include "{(runner / "zz_ovl_FIELD_functions.h").as_posix()}"')
src = seam_patch.patch(src)
(patch / 'src').mkdir(exist_ok=True)
(patch / 'src' / name).write_text(src)

unit = patch / 'unity_818_cxx.cxx'
text = (unity / unit.name).read_text()
include = f'#include "{(runner / name).as_posix()}"'
assert text.count(include) == 1
unit.write_text(text.replace(include, f'#include "src/{name}"'))
obj = patch / 'unity_818_cxx.obj'
compile_flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
assert count == 1
compile_flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "field.pdb"}"', compile_flags)
assert count == 1
response = patch / 'unity_818_cxx.rsp'
response.write_text(f'{compile_flags}\n"{unit}"\n', encoding='ascii')
subprocess.run(['cl', f'@{response}'], check=True, cwd=game)

options = (game / 'gy-entry' / 'gyentry-link.rsp').read_text()
old_obj = str(work / 'field-test-objects' / 'UNITY_818_CXX.OBJ')
assert options.count(f'"{old_obj}"') == 1, old_obj
options = options.replace(f'"{old_obj}"', f'"{obj}"')
shutil.copyfile(game / 'vu-gs-gyentry.pgd', game / 'vu-gs-gyseam.pgd')
assert options.count('vu-gs-gyentry.pgd') == 1
options = options.replace('vu-gs-gyentry.pgd', 'vu-gs-gyseam.pgd')
assert options.count('ps2EntryRunner.vulkan-gyentry.') >= 3
options = options.replace('ps2EntryRunner.vulkan-gyentry.', 'ps2EntryRunner.vulkan-gyseam.')
response = patch / 'gyseam-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
print('Built', game / 'ps2EntryRunner.vulkan-gyseam.exe')
