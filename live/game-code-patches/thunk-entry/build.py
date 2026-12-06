# Builds ps2EntryRunner.vulkan-thunkfix.exe: the gtlite build plus 58 more FIELD overlay entry points.
# The game froze in a town with [guest-branch:missing-target] ... target=0x513600: a C++ "this"
# adjustor thunk (j 0x512580 with a0 -= 0x14 in the delay slot) placed after the end of 0x513550,
# reached only through a vtable (JALR from 0x409f44), and PS2Recomp had no entry for it. The scan
# in find_thunks.py found 57 more thunks of the same kind (a0 -= 0x24, after the end of field object
# class functions) with no entry; all 58 get one (FIELD.toml = gy-entry's plus these).
# Regenerated with ps2_recomp.exe and C:/shc/scripts/ovlbank.py (see build.cmd); compared with
# gy-entry's output, each of the 58 functions only gains one entry case and label, plus the bank
# table. This script compiles the 42 unity units holding those files (the stock unit source with
# the changed files taken from bank/) and links them over the gtlite build.
from concurrent.futures import ThreadPoolExecutor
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

changed = [line.strip() for line in (patch / 'bank-changed.txt').read_text().splitlines() if line.strip()]
units = {}
for source in changed:
    include = f'#include "{(runner / source).as_posix()}"'
    hits = [u for u in unity.glob('unity_*_cxx.cxx') if include in u.read_text()]
    assert len(hits) == 1, (source, hits)
    units.setdefault(hits[0].name, []).append(source)
print(len(changed), 'changed files in', len(units), 'units')


def compile_unit(item):
    name, sources = item
    text = (unity / name).read_text()
    for source in sources:
        include = f'#include "{(runner / source).as_posix()}"'
        assert text.count(include) == 1, include
        text = text.replace(include, f'#include "bank/{source}"')
    unit = patch / name
    unit.write_text(text)
    obj = unit.with_suffix('.obj')
    compile_flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
    assert count == 1
    pdb = patch / f'field-{unit.stem}.pdb'
    compile_flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{pdb}"', compile_flags)
    assert count == 1
    response = unit.with_suffix('.rsp')
    response.write_text(f'{compile_flags}\n"{unit}"\n', encoding='ascii')
    r = subprocess.run(['cl', f'@{response}'], cwd=game, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f'{name}: {r.stdout[-2000:]}{r.stderr[-2000:]}')
    return name, obj


with ThreadPoolExecutor(max_workers=6) as pool:
    built = dict(pool.map(compile_unit, units.items()))

options = (work / 'claude-gtlite' / 'gtlite-link.rsp').read_text()
tokens = re.findall(r'"[^"]+"', options)
for name, obj in built.items():
    stem = name[:-len('.cxx')].lower() + '.obj'
    old = [t for t in tokens if t.strip('"').lower().endswith('\\' + stem)]
    assert len(old) == 1, (name, old)
    options = options.replace(old[0], f'"{obj}"')
shutil.copyfile(game / 'vu-gs-gtlite.pgd', game / 'vu-gs-thunkfix.pgd')
assert options.count('vu-gs-gtlite.pgd') == 1
options = options.replace('vu-gs-gtlite.pgd', 'vu-gs-thunkfix.pgd')
assert options.count('ps2EntryRunner.vulkan-gtlite.') >= 3
options = options.replace('ps2EntryRunner.vulkan-gtlite.', 'ps2EntryRunner.vulkan-thunkfix.')
response = patch / 'thunkfix-link.rsp'
response.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{response}'], cwd=game, capture_output=True, text=True)
(patch / 'link-thunkfix.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-thunkfix.exe')
