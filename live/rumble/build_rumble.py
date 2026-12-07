# Builds ps2EntryRunner.vulkan-rumble.exe: the stickfix build plus controller vibration
# (patch_rumble.py -> Pad.cpp, rumble_xinput.cpp). Both objects are linked ahead of ps2_runtime.lib,
# so this Pad.obj replaces the library's. Run from build_rumble.cmd.
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
stickfix = work / 'claude-stickfix'
stubs = Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/Stubs')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_rumble.py')], check=True)

base = (stickfix / 'pad-compile.rsp').read_text()
objs = []
for name in ('Pad', 'rumble_xinput'):
    flags = base
    for old_path, new_path in ((stickfix / 'ps2_pad.obj', here / f'{name}.obj'),
                               (stickfix / 'stickfix-pad.pdb', here / f'{name}.pdb'),
                               (stickfix / 'ps2_pad.cpp', here / f'{name}.cpp')):
        assert flags.count(str(old_path)) == 1, old_path
        flags = flags.replace(str(old_path), str(new_path))
    assert flags.count(f'/I"{stickfix}"') == 1
    flags = flags.replace(f'/I"{stickfix}"', f'/I"{here}" /I"{stubs}"')
    rsp = here / f'{name}-compile.rsp'
    rsp.write_text(flags, encoding='ascii')
    subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)
    objs.append(here / f'{name}.obj')

options = (stickfix / 'stickfix-link.rsp').read_text()
lib = '"C:\\shc\\port\\out\\dbg\\ps2xRuntime\\Release\\ps2_runtime.lib"'
assert options.count(lib) == 1, lib
options = options.replace(lib, ' '.join(f'"{o}"' for o in objs) + ' ' + lib)
shutil.copyfile(game / 'vu-gs-stickfix.pgd', game / 'vu-gs-rumble.pgd')
assert options.count('vu-gs-stickfix.pgd') == 1
options = options.replace('vu-gs-stickfix.pgd', 'vu-gs-rumble.pgd')
assert options.count('ps2EntryRunner.vulkan-stickfix.') >= 3
options = options.replace('ps2EntryRunner.vulkan-stickfix.', 'ps2EntryRunner.vulkan-rumble.')
out = here / 'rumble-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-rumble.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower() or re.search(r'Pad\.obj.*LNK4006', line):
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-rumble.exe')
