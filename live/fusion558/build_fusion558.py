# Builds ps2EntryRunner.vulkan-fusion558.exe: the tickbudget build (run-tickbudget-test.cmd) with this
# folder's PS2_RUNTIME_FUSION.obj (claude-gsfront's ps2_runtime_fusion.cpp plus patch_fusion558.py:
# the attack-stall recovery also fires when the attacker's effect list holds only its own type-20
# items; PS2X_SHC_ATTACK_RECOVERY_LIST=0 = old check). Build claude-tickbudget first.
# Run from build_fusion558.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
gsfront = work / 'claude-gsfront'

flags = (gsfront / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((gsfront / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (gsfront / 'gsfront-runtime.pdb', here / 'fusion558-runtime.pdb'),
                           (gsfront / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert flags.count(str(old_path)) == 1, old_path
    flags = flags.replace(str(old_path), str(new_path))
runtime_rsp = here / 'runtime-compile.rsp'
runtime_rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{runtime_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-tickbudget' / 'tickbudget-link.rsp').read_text()
old = '"' + str(gsfront / 'PS2_RUNTIME_FUSION.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_RUNTIME_FUSION.obj') + '"')
assert rsp.count('vu-gs-tickbudget.pgd') == 1
shutil.copyfile(game / 'vu-gs-tickbudget.pgd', game / 'vu-gs-fusion558.pgd')
rsp = rsp.replace('vu-gs-tickbudget.pgd', 'vu-gs-fusion558.pgd')
assert rsp.count('ps2EntryRunner.vulkan-tickbudget.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-tickbudget.', 'ps2EntryRunner.vulkan-fusion558.')
out = here / 'fusion558-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-fusion558.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-fusion558.exe')
