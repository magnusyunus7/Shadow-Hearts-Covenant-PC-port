# Builds ps2EntryRunner.vulkan-lantern.exe: the gstitle build plus one more FIELD overlay entry
# point, 0x514320. That function follows 0x513a70 directly and PS2Recomp folded it into it, so it
# had no entry; the main executable calls it with JAL from 0x3f95bc (first seen right after
# getting the lantern, entering the dark area), and the main thread stopped there.
# FIELD.toml = ring-tutorial's plus "ovl_entry_00514320@0x00514320"; out_FIELD from ps2_recomp.exe,
# bank/ from C:/shc/scripts/ovlbank.py (see build.cmd). Only the bank table and 0x513a70 change.
from pathlib import Path
import re
import shutil
import subprocess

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
options = (work / 'claude-gstitle' / 'gstitle-link.rsp').read_text()
for number, source, old_obj in [
        (666, 'zz_ovl_FIELD_bank.cpp', str(game / 'ring-tutorial' / 'unity_666_cxx.obj')),
        (837, 'zz_ovl_FIELD_sub_00513A70_0x513a70.cpp', str(work / 'field-test-objects' / 'UNITY_837_CXX.OBJ'))]:
    name = f'unity_{number}_cxx'
    unit = patch / f'{name}.cxx'
    original = (unity / unit.name).read_text()
    include = f'#include "{(runner / source).as_posix()}"'
    assert original.count(include) == 1, include
    unit.write_text(original.replace(include, f'#include "bank/{source}"'))
    obj = patch / f'{name}.obj'
    compile_flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
    assert count == 1
    compile_flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "field.pdb"}"', compile_flags)
    assert count == 1
    response = patch / f'{name}.rsp'
    response.write_text(f'{compile_flags}\n"{unit}"\n', encoding='ascii')
    subprocess.run(['cl', f'@{response}'], check=True, cwd=game)
    old_obj = old_obj.replace('/', '\\')
    assert options.count(f'"{old_obj}"') == 1, old_obj
    options = options.replace(f'"{old_obj}"', '"' + str(obj).replace('/', '\\') + '"')
shutil.copyfile(game / 'vu-gs-gstitle.pgd', game / 'vu-gs-lantern.pgd')
assert options.count('vu-gs-gstitle.pgd') == 1
options = options.replace('vu-gs-gstitle.pgd', 'vu-gs-lantern.pgd')
assert options.count('ps2EntryRunner.vulkan-gstitle.') >= 3
options = options.replace('ps2EntryRunner.vulkan-gstitle.', 'ps2EntryRunner.vulkan-lantern.')
response = patch / 'lantern-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
print('Built', game / 'ps2EntryRunner.vulkan-lantern.exe')
