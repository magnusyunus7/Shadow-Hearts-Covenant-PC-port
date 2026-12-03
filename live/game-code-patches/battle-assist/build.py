from pathlib import Path
import re
import shutil
import subprocess

patch = Path(__file__).resolve().parent
game = patch.parent
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
sources = Path('C:/shc/port/ps2xRuntime/src/runner')
unity = build / 'CMakeFiles/ps2EntryRunner.dir/Unity'
tlog = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in tlog.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')
options = (game / 'game-ring-link.rsp').read_text()

runtime = (game / 'ps2_runtime_battle_probe.cpp').read_text()
runtime = '#include "battle_assist.h"\n' + runtime
marker = '    const uint64_t currentTick = m_eeScheduler->currentVSyncTick();'
assert runtime.count(marker) == 1
runtime = runtime.replace(marker, '''
    if (shc_battle_assist::enabled())
        shc_battle_assist::refill(m_memory.getRDRAM());

''' + marker)
marker = '    ctx->pc = targetPc;\n    const bool isCall'
assert runtime.count(marker) == 1
runtime = runtime.replace(marker, '''
    // Refresh immediately before the game's battle outcome and sanity checks.
    if (targetPc == 0x6a83d0u && shc_battle_assist::enabled())
        shc_battle_assist::refill(rdram);

''' + marker)
(patch / 'ps2_runtime_battle_assist.cpp').write_text(runtime, encoding='utf-8')
response = patch / 'runtime.rsp'
runtime_flags = (game / 'PS2_RUNTIME_BATTLE_PROBE.rsp').read_text()
runtime_flags = runtime_flags.replace('PS2_RUNTIME_BATTLE_PROBE.', 'battle-assist/PS2_RUNTIME_BATTLE_ASSIST.')
runtime_flags = runtime_flags.replace('ps2_runtime_battle_probe.cpp', 'battle-assist/ps2_runtime_battle_assist.cpp')
response.write_text('/I. ' + runtime_flags, encoding='ascii')
subprocess.run(['cl', f'@{response}'], check=True, cwd=game)
options = options.replace('PS2_RUNTIME_BATTLE_PROBE.obj', 'battle-assist\\PS2_RUNTIME_BATTLE_ASSIST.obj')

# Preserve the exact guest code at all other instructions in these generated functions.
mp = {'6a597c', '6a59d4'}
sp = {'6a649c', '6a6540', '6437a0', '6437f0', '6443b0', '6443f0'}
hp = {'643848', '643888', '643908', '644470', '64d848', '64d898', '64d938'}
pcs = hp | mp | sp
for number in (656, 661, 662):
    name = f'unity_{number}_cxx'
    unit = patch / f'{name}.cxx'
    original = (unity / unit.name).read_text()
    for include in re.findall(r'#include "(.*)"', original):
        source = Path(include)
        if not re.search(r'_(?:00642C10|0064D1C0|006A58E0|006A62F0)_', source.name):
            continue
        text = source.read_text()
        wanted = {pc for pc in pcs if f'// 0x{pc}:' in text}
        assert wanted
        for pc in sorted(wanted):
            pattern = rf'(// 0x{pc}:.*\n(?:[^\n]*\n){{0,5}}?[ \t]+)(WRITE(?:16|32))\(ADD32\((GPR_U32\(ctx, \d+\)), (\d+)\), ([^\n]+)\);'
            def replace(match):
                prefix, write, actor, offset, value = match.groups()
                field = {'304': 300, '310': 308, '314': 312}[offset]
                kind = 'uint32_t' if write == 'WRITE32' else 'uint16_t'
                return (f'{prefix}{write}(ADD32({actor}, {offset}), '
                        f'shc_battle_assist::protect<{kind}>(rdram, {actor}, {field}, {value}));')
            text, count = re.subn(pattern, replace, text)
            assert count == 1, (pc, source)
        pcs -= wanted
        (patch / source.name).write_text('#include "battle_assist.h"\n' + text)
        original = original.replace(f'#include "{include}"', f'#include "{source.name}"')
    if original == (unity / unit.name).read_text():
        continue
    unit.write_text(original)
    obj = patch / f'{name}.obj'
    compile_flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
    assert count == 1
    compile_flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "battle.pdb"}"', compile_flags)
    assert count == 1
    response = patch / f'{name}.rsp'
    response.write_text(f'{compile_flags}\n/I"{sources}"\n"{unit}"\n', encoding='ascii')
    subprocess.run(['cl', f'@{response}'], check=True, cwd=game)
    options, count = re.subn(r'"[^"\r\n]*\\field-test-objects\\'+name.upper()+r'\.OBJ"',
                             lambda _: f'"{obj}"', options)
    assert count == 1
assert not pcs, pcs
shutil.copyfile(game / 'vu-gs-ring-test.pgd', game / 'vu-gs-assist-test.pgd')
options = options.replace('vu-gs-ring-test.pgd', 'vu-gs-assist-test.pgd')
options = options.replace('ps2EntryRunner.vulkan-ring-test.', 'ps2EntryRunner.vulkan-assist-test.')
response = game / 'game-assist-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
