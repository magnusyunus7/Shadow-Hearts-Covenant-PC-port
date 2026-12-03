from pathlib import Path
import re
import shutil
import subprocess

patch = Path(__file__).resolve().parent
work = patch.parent
game = work / 'vulkan-prototype/game'
port = Path('C:/shc/port')
runner = port / 'ps2xRuntime/src/runner'
build = port / 'out/dbg/ps2xRuntime'


def replace_once(text, old, new):
    assert text.count(old) == 1, old
    return text.replace(old, new, 1)


def compile_source(flags, source, name):
    obj = patch / f'{name}.obj'
    for option, path in [('Fo', obj), ('Fd', patch / f'{name}.pdb')]:
        flags, count = re.subn(r'/' + option + r'"[^"]+"', lambda _: f'/{option}"{path}"', flags)
        assert count == 1
    response = patch / f'{name}.rsp'
    response.write_text(f'{flags}\n"{source}"\n', encoding='ascii')
    subprocess.run(['cl', f'@{response}'], cwd=game, check=True)
    return obj


callback = 'sub_00290F60_0x290f60.cpp'
source = (runner / callback).read_text()
source = replace_once(source, '    switch (ctx->pc) {',
                      '    switch (ctx->pc) {\n        case 0x290f70u: goto label_290f70;')
source = replace_once(source, '    // 0x290f70:', 'label_290f70:\n    // 0x290f70:')
(patch / callback).write_text(source)
unit = 'unity_247_cxx.cxx'
source = (build / 'CMakeFiles/ps2EntryRunner.dir/Unity' / unit).read_text()
source = replace_once(source, f'#include "{(runner / callback).as_posix()}"', f'#include "{callback}"')
(patch / unit).write_text(source)
tlog = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in tlog.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')
unit_obj = compile_source(flags, patch / unit, 'unity_247_cxx')

table = (runner / 'register_functions.cpp').read_text()
slot = (0x290f70 - 0x200008) // 4
assert f'g_ps2RecompiledFunctionTable[{slot}]' not in table
anchor = '        g_ps2RecompiledFunctionTable[148438] = sub_00290F60_0x290f60; // 0x290f60\n'
table = replace_once(table, anchor, anchor + (
    f'        g_ps2RecompiledFunctionTable[{slot}] = sub_00290F60_0x290f60; // 0x290f70\n'))
table_source = patch / 'register_functions.cpp'
table_source.write_text(table)
flags = (work / 'rng-register_functions.rsp').read_text().splitlines()[0]
table_obj = compile_source(flags, table_source, 'register_functions')

options = (work / 'domremy/game-fmac.rsp').read_text()
options = replace_once(options, str(work / 'field-test-objects/UNITY_247_CXX.OBJ'), str(unit_obj))
options = replace_once(options, str(work / 'rng-register_functions.obj'), str(table_obj))
shutil.copyfile(game / 'vu-gs-domremy-fmac.pgd', game / 'vu-gs-soul-charge.pgd')
options = options.replace('vu-gs-domremy-fmac.pgd', 'vu-gs-soul-charge.pgd')
options = options.replace('ps2EntryRunner.vulkan-domremy-fmac.', 'ps2EntryRunner.vulkan-soul-charge.')
response = patch / 'link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], cwd=game, check=True)
