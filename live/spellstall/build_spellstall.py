# Builds ps2EntryRunner.vulkan-spellstall.exe: the fusion558 build (run-fusion558-test.cmd) with this
# folder's PS2_RUNTIME_FUSION.obj (claude-fusion558's ps2_runtime_fusion.cpp plus patch_spellstall.py:
# the attack-stall recovery also accepts spell flags 0x61; PS2X_SHC_ATTACK_RECOVERY_SPELL=0 = only
# 0x60). Compiled with claude-gsfront's flags. Build claude-fusion558 first. Run from build_spellstall.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
gsfront = work / 'claude-gsfront'

flags = (gsfront / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((gsfront / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (gsfront / 'gsfront-runtime.pdb', here / 'spellstall-runtime.pdb'),
                           (gsfront / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-fusion558' / 'fusion558-link.rsp').read_text()
old = '"' + str(work / 'claude-fusion558' / 'PS2_RUNTIME_FUSION.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_RUNTIME_FUSION.obj') + '"')
assert rsp.count('vu-gs-fusion558.pgd') == 1
shutil.copyfile(game / 'vu-gs-fusion558.pgd', game / 'vu-gs-spellstall.pgd')
rsp = rsp.replace('vu-gs-fusion558.pgd', 'vu-gs-spellstall.pgd')
assert rsp.count('ps2EntryRunner.vulkan-fusion558.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-fusion558.', 'ps2EntryRunner.vulkan-spellstall.')
out = here / 'spellstall-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-spellstall.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-spellstall.exe')
