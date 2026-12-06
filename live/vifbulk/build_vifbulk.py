# Builds ps2EntryRunner.vulkan-vifbulk.exe: the titlesimd build with this folder's
# ps2_vif1_interpreter.obj (patch_vifbulk.py: whole UNPACK commands in one pass; PS2X_VIF_BULK=0 = off,
# PS2X_VIF_BULK_CHECK=1 = compare with the old loop), and writes run-vifbulk-test.cmd next to it.
# Compile flags: claude-vifunpack's vif-compile.rsp with this folder's paths. Run from build_vifbulk.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vifunpack = work / 'claude-vifunpack'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_vifbulk.py')], check=True)
flags = (vifunpack / 'vif-compile.rsp').read_text()
for old, new in ((vifunpack / 'ps2_vif1_interpreter.cpp', here / 'ps2_vif1_interpreter.cpp'),
                 (vifunpack / 'ps2_vif1_interpreter.obj', here / 'ps2_vif1_interpreter.obj'),
                 (vifunpack / 'vifunpack.pdb', here / 'vifbulk.pdb')):
    assert flags.count(str(old)) == 1, old
    flags = flags.replace(str(old), str(new))
flags = flags.replace(f'/I"{vifunpack}"', f'/I"{here}"')
rsp = here / 'vif-compile.rsp'
rsp.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)

link = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
old = '"' + str(vifunpack / 'ps2_vif1_interpreter.obj') + '"'
assert link.count(old) == 1, old
link = link.replace(old, '"' + str(here / 'ps2_vif1_interpreter.obj') + '"')
assert link.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-vifbulk.pgd')
link = link.replace('vu-gs-titlesimd.pgd', 'vu-gs-vifbulk.pgd')
assert link.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
link = link.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-vifbulk.')
out = here / 'vifbulk-link.rsp'
out.write_text(link, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vifbulk.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-vifbulk.exe')

# Launcher: a header for this build, then run-titlesimd-test.cmd with the runner override changed.
base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vifbulk.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster VIF1 UNPACK (claude-vifbulk): the titlesimd build (run-titlesimd-test.cmd), but VIF1',
    'rem   UNPACK commands without a mask are unpacked into VU1 memory in one pass by a loop made for',
    'rem   their format, instead of working out every vector separately. Same results.',
    'rem   PS2X_VIF_BULK=0 (or --no-bulk) = old loop; PS2X_VIF_BULK_CHECK=1 (or --check) runs both',
    'rem   and reports any difference.',
    'set "PS2X_VIF_BULK="',
    'set "PS2X_VIF_BULK_CHECK="',
    'if /i "%~1"=="--no-bulk" set "PS2X_VIF_BULK=0"',
    'if /i "%~1"=="--check" set "PS2X_VIF_BULK_CHECK=1"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-vifbulk-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-vifbulk-test.cmd')
