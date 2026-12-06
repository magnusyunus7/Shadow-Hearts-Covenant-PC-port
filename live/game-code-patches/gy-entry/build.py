# Builds ps2EntryRunner.vulkan-gyentry.exe: the gsasync2 build plus one more FIELD overlay entry
# point, 0x4ecd30. That function follows the jump stub at 0x4ecd10 and PS2Recomp folded it into
# 0x4ecbd0, so it had no entry; the main executable calls it with JALR from 0x2237f8 (seen when
# entering the Graveyard), and the main thread stopped there
# ([guest-branch:missing-target] ... target=0x4ecd30).
# FIELD.toml = lantern-entry's plus "ovl_entry_004ECD30@0x004ECD30"; out_FIELD from ps2_recomp.exe,
# bank/ from C:/shc/scripts/ovlbank.py (see build.cmd). Only the bank table and 0x4ecbd0 change.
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
options = (work / 'claude-gsasync2' / 'gsasync2-link.rsp').read_text()
for number, sources, old_obj in [
        (666, ['zz_ovl_FIELD_bank.cpp'], str(game / 'lantern-entry' / 'unity_666_cxx.obj')),
        (783, ['zz_ovl_FIELD_sub_004ECBD0_0x4ecbd0.cpp'], str(work / 'field-test-objects' / 'UNITY_783_CXX.OBJ'))]:
    name = f'unity_{number}_cxx'
    unit = patch / f'{name}.cxx'
    text = (unity / unit.name).read_text()
    for source in sources:
        include = f'#include "{(runner / source).as_posix()}"'
        assert text.count(include) == 1, include
        text = text.replace(include, f'#include "bank/{source}"')
    unit.write_text(text)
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
shutil.copyfile(game / 'vu-gs-gsasync2.pgd', game / 'vu-gs-gyentry.pgd')
assert options.count('vu-gs-gsasync2.pgd') == 1
options = options.replace('vu-gs-gsasync2.pgd', 'vu-gs-gyentry.pgd')
assert options.count('ps2EntryRunner.vulkan-gsasync2.') >= 3
options = options.replace('ps2EntryRunner.vulkan-gsasync2.', 'ps2EntryRunner.vulkan-gyentry.')
response = patch / 'gyentry-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
print('Built', game / 'ps2EntryRunner.vulkan-gyentry.exe')
