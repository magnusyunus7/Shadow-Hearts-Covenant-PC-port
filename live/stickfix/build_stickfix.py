# Builds ps2EntryRunner.vulkan-stickfix.exe: the entryfix build with this folder's ps2_pad.obj
# (patch_stickfix.py: diagonal stick pushes reach the full PS2 range) in place of claude-padscript's.
# Run from build_stickfix.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
padscript = work / 'claude-padscript'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_stickfix.py')], check=True)

flags = (padscript / 'pad-compile.rsp').read_text()
for old_path, new_path in ((padscript / 'ps2_pad.obj', here / 'ps2_pad.obj'),
                           (padscript / 'padscript-pad.pdb', here / 'stickfix-pad.pdb'),
                           (padscript / 'ps2_pad.cpp', here / 'ps2_pad.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
assert flags.count(f'/I"{padscript}"') == 1
flags = flags.replace(f'/I"{padscript}"', f'/I"{here}"')
rsp = here / 'pad-compile.rsp'
rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)

options = (work / 'claude-mainentry' / 'entryfix-link.rsp').read_text()
old_obj = f'"{padscript / "ps2_pad.obj"}"'
assert options.count(old_obj) == 1, old_obj
options = options.replace(old_obj, f'"{here / "ps2_pad.obj"}"')
shutil.copyfile(game / 'vu-gs-entryfix.pgd', game / 'vu-gs-stickfix.pgd')
assert options.count('vu-gs-entryfix.pgd') == 1
options = options.replace('vu-gs-entryfix.pgd', 'vu-gs-stickfix.pgd')
assert options.count('ps2EntryRunner.vulkan-entryfix.') >= 3
options = options.replace('ps2EntryRunner.vulkan-entryfix.', 'ps2EntryRunner.vulkan-stickfix.')
out = here / 'stickfix-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-stickfix.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-stickfix.exe')
