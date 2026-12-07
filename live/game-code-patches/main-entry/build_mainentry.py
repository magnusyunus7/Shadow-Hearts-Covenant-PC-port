# Builds ps2EntryRunner.vulkan-entryfix.exe: the thunkfix build plus one more main-program entry,
# 0x290f70. FIELD code at 0x4d56e0 passes 0x290f70/0x290fc0 as constructor/destructor (3 elements of
# 0x18 bytes) to an array-construct helper, which calls the constructor through a pointer. 0x290f70
# is a function right after the adjustor thunk at 0x290f60; PS2Recomp folded it into sub_00290F60
# with no entry, so the call would stop the main thread ([guest-branch:missing-target]).
# main_entries.toml = C:/shc/config/main_overlay_entries.toml plus "ovlcall_00290F70@0x00290F70".
# The ZMAIN supplement bank (main functions that gained entries; consulted when the main table has
# no entry) is rebuilt from the new output with its 236 functions plus sub_00290F60; built the same
# way without the new function it is byte-identical to the stock bank (checked). The new
# sub_00290F60 differs from the stock one only by the 0x290f70 entry case and label.
# Steps: ps2_recomp.exe main_entries.toml (-> out/), then this script.
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runner = Path('C:/shc/port/ps2xRuntime/src/runner')
out = here / 'out'
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
unity = build / 'CMakeFiles/ps2EntryRunner.dir/Unity'

# --- ZMAIN bank from the new output -------------------------------------------------------------
names = sorted(f.name[len('zz_ovl_ZMAIN_'):] for f in runner.glob('zz_ovl_ZMAIN_*.cpp')
               if f.name != 'zz_ovl_ZMAIN_bank.cpp')
new_file = 'sub_00290F60_0x290f60.cpp'
stage = here / 'stage'
if stage.exists():
    shutil.rmtree(stage)
stage.mkdir()
funcs = set()
for n in names + [new_file]:
    shutil.copyfile(out / n, stage / n)
    funcs.add(re.search(r'^void (\w+)\(uint8_t\* rdram', (out / n).read_text(errors='surrogateescape'), re.M).group(1))
shutil.copyfile(out / 'ps2_recompiled_functions.h', stage / 'ps2_recompiled_functions.h')
reg = (out / 'register_functions.cpp').read_text()
keep = [line for line in reg.splitlines()
        if not re.search(r'g_ps2RecompiledFunctionTable\[\d+\] = (\w+);', line)
        or re.search(r'= (\w+);', line).group(1) in funcs]
(stage / 'register_functions.cpp').write_text('\n'.join(keep) + '\n')
bank = here / 'bank'
if bank.exists():
    shutil.rmtree(bank)
bank.mkdir()
subprocess.run(['py', '-3.11', 'C:/shc/scripts/ovlbank.py', str(stage), 'ZMAIN', '-', str(bank)], check=True)

# --- compile: the unity unit holding the bank, and the new function -----------------------------
command_log = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in command_log.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')


def compile_unit(name, text):
    unit = here / f'{name}.cxx'
    unit.write_text(text)
    obj = here / f'{name}.obj'
    f, n = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
    assert n == 1
    f, n = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{here / (name + ".pdb")}"', f)
    assert n == 1
    rsp = here / f'{name}.rsp'
    rsp.write_text(f'{f}\n"{unit}"\n', encoding='ascii')
    subprocess.run(['cl', f'@{rsp}'], check=True, cwd=game)
    return obj


bank_include = f'#include "{(runner / "zz_ovl_ZMAIN_bank.cpp").as_posix()}"'
bank_unit, = [u for u in unity.glob('unity_*_cxx.cxx') if bank_include in u.read_text()]
text = bank_unit.read_text()
text = text.replace(bank_include, f'#include "{(bank / "zz_ovl_ZMAIN_bank.cpp").as_posix()}"')
bank_obj = compile_unit(bank_unit.stem, text)
new_obj = compile_unit('zmain_290f60', f'#include "{(bank / ("zz_ovl_ZMAIN_" + new_file)).as_posix()}"\n')

# --- link over the thunkfix build ---------------------------------------------------------------
options = (game / 'thunk-entry' / 'thunkfix-link.rsp').read_text()
tokens = re.findall(r'"[^"]+"', options)
old = [t for t in tokens if t.strip('"').lower().endswith('\\' + bank_unit.stem.lower() + '.obj')]
assert len(old) == 1, old
options = options.replace(old[0], f'"{bank_obj}"\n"{new_obj}"')
shutil.copyfile(game / 'vu-gs-thunkfix.pgd', game / 'vu-gs-entryfix.pgd')
assert options.count('vu-gs-thunkfix.pgd') == 1
options = options.replace('vu-gs-thunkfix.pgd', 'vu-gs-entryfix.pgd')
assert options.count('ps2EntryRunner.vulkan-thunkfix.') >= 3
options = options.replace('ps2EntryRunner.vulkan-thunkfix.', 'ps2EntryRunner.vulkan-entryfix.')
rsp = here / 'entryfix-link.rsp'
rsp.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{rsp}'], cwd=game, capture_output=True, text=True)
(here / 'link-entryfix.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-entryfix.exe')
