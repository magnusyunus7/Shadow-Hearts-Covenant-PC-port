from pathlib import Path
import re
import shutil
import subprocess

patch = Path(__file__).resolve().parent
game = patch.parent
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
unity = build / 'CMakeFiles/ps2EntryRunner.dir/Unity'
command_log = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in command_log.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')
runner = Path('C:/shc/port/ps2xRuntime/src/runner')
options = (game / 'game-battle-link.rsp').read_text()
for number, source in [(666, 'zz_ovl_FIELD_bank.cpp'),
                       (731, 'zz_ovl_FIELD_sub_004ABF70_0x4abf70.cpp')]:
    name = f'unity_{number}_cxx'
    unit = patch / f'{name}.cxx'
    original = (unity / unit.name).read_text()
    include = f'#include "{(runner / source).as_posix()}"'
    assert original.count(include) == 1
    unit.write_text(original.replace(include, f'#include "bank/{source}"'))
    obj = patch / f'{name}.obj'
    compile_flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
    assert count == 1
    compile_flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "field.pdb"}"', compile_flags)
    assert count == 1
    response = patch / f'{name}.rsp'
    response.write_text(f'{compile_flags}\n"{unit}"\n', encoding='ascii')
    subprocess.run(['cl', f'@{response}'], check=True, cwd=game)
    options, count = re.subn(r'"[^"\r\n]*\\field-test-objects\\'+name.upper()+r'\.OBJ"',
                             lambda _: f'"{obj}"', options)
    assert count == 1
shutil.copyfile(game / 'vu-gs-battle-test.pgd', game / 'vu-gs-ring-test.pgd')
options = options.replace('vu-gs-battle-test.pgd', 'vu-gs-ring-test.pgd')
options = options.replace('ps2EntryRunner.vulkan-battle-test.', 'ps2EntryRunner.vulkan-ring-test.')
response = game / 'game-ring-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
