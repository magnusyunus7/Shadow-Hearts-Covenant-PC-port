# Builds ps2EntryRunner.vulkan-vifimg.exe: the vu1reset build with this folder's ps2_vif1_interpreter.obj
# (patch_vifimg.py on claude-vifbulk's source, vifbulk's compile line; PS2X_VIF_IMAGE_BUF=0 = vu1reset),
# and writes run-vifimg-test.cmd on top of run-vu1reset-test.cmd. Run from build_vifimg.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vifbulk = work / 'claude-vifbulk'

subprocess.run([sys.executable, '-I', str(here / 'patch_vifimg.py')], check=True)
flags = (vifbulk / 'vif-compile.rsp').read_text()
for old, new in ((vifbulk / 'ps2_vif1_interpreter.cpp', here / 'ps2_vif1_interpreter.cpp'),
                 (vifbulk / 'ps2_vif1_interpreter.obj', here / 'ps2_vif1_interpreter.obj'),
                 (vifbulk / 'vifbulk.pdb', here / 'vifimg.pdb')):
    assert flags.count(str(old)) == 1, old
    flags = flags.replace(str(old), str(new))
assert flags.count(f'/I"{vifbulk}"') == 1
flags = flags.replace(f'/I"{vifbulk}"', f'/I"{here}"')
rsp = here / 'vif-compile.rsp'
rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)

link = (work / 'claude-vu1reset' / 'vu1reset-link.rsp').read_text()
old = '"' + str(vifbulk / 'ps2_vif1_interpreter.obj') + '"'
assert link.count(old) == 1, old
link = link.replace(old, '"' + str(here / 'ps2_vif1_interpreter.obj') + '"')
assert link.count('vu-gs-vu1reset.pgd') == 1
shutil.copyfile(game / 'vu-gs-vu1reset.pgd', game / 'vu-gs-vifimg.pgd')
link = link.replace('vu-gs-vu1reset.pgd', 'vu-gs-vifimg.pgd')
assert link.count('ps2EntryRunner.vulkan-vu1reset.') >= 3
link = link.replace('ps2EntryRunner.vulkan-vu1reset.', 'ps2EntryRunner.vulkan-vifimg.')
out = here / 'vifimg-link.rsp'
out.write_text(link, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vifimg.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-vifimg.exe')
base = (game / 'run-vu1reset-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1reset.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vifimg.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Texture uploads without a new buffer per piece (claude-vifimg): run-vu1reset-test.cmd, but a',
          'rem   texture upload that goes on in the next VIF1 DIRECT is wrapped in its IMAGE tag in one reused',
          'rem   buffer instead of a new zero-filled vector each time. Same bytes to the GS.',
          'rem   --vif-image-old = a new vector each time as before.',
          'set "PS2X_VIF_IMAGE_BUF="',
          'for %%a in (%*) do if /i "%%~a"=="--vif-image-old" set "PS2X_VIF_IMAGE_BUF=0"',
          'rem Everything below is run-vu1reset-test.cmd.']
(game / 'run-vifimg-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-vifimg-test.cmd')
