# Builds ps2EntryRunner.vulkan-dsrumble.exe: the discswap2 build with rumble_pad.cpp (XInput pads
# plus DualShock 4 / DualSense through their own HID output reports) in place of claude-rumble's
# rumble_xinput.obj (hid.lib and setupapi.lib come from #pragma comment in rumble_pad.cpp).
# Run from build_dsrumble.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
stickfix = work / 'claude-stickfix'
rumble = work / 'claude-rumble'
discswap = work / 'claude-discswap'

flags = (stickfix / 'pad-compile.rsp').read_text()
for old_path, new_path in ((stickfix / 'ps2_pad.obj', here / 'rumble_pad.obj'),
                           (stickfix / 'stickfix-pad.pdb', here / 'rumble_pad.pdb'),
                           (stickfix / 'ps2_pad.cpp', here / 'rumble_pad.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
assert flags.count(f'/I"{stickfix}"') == 1
flags = flags.replace(f'/I"{stickfix}"', f'/I"{here}"')
rsp = here / 'rumble_pad-compile.rsp'
rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)

options = (discswap / 'discswap-link.rsp').read_text()
old_obj = f'"{rumble / "rumble_xinput.obj"}"'
assert options.count(old_obj) == 1, old_obj
options = options.replace(old_obj, f'"{here / "rumble_pad.obj"}"')
shutil.copyfile(game / 'vu-gs-discswap2.pgd', game / 'vu-gs-dsrumble.pgd')
assert options.count('vu-gs-discswap2.pgd') == 1
options = options.replace('vu-gs-discswap2.pgd', 'vu-gs-dsrumble.pgd')
assert options.count('ps2EntryRunner.vulkan-discswap2.') >= 3
options = options.replace('ps2EntryRunner.vulkan-discswap2.', 'ps2EntryRunner.vulkan-dsrumble.')
out = here / 'dsrumble-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-dsrumble.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-dsrumble.exe')
