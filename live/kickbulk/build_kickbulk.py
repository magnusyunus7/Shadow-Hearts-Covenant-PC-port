# Builds ps2EntryRunner.vulkan-kickbulk.exe: the titlesimd build with this folder's vu_core.obj
# (patch_kickbulk.py: XGKICK catch-up in runs of qwords; PS2X_VU1_KICK_BULK=0 = off), and writes
# run-kickbulk-test.cmd next to it. Same compile flags as claude-vuaot\build_vuaot.py's vu_core.obj.
# Run from build_kickbulk.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
obj = here / 'game-obj'
obj.mkdir(exist_ok=True)

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_kickbulk.py')], check=True)
includes = ['/I', str(vuaot), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
common = ['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20']
subprocess.run(common + ['/GL'] + includes + ['/Fo' + str(obj) + '\\', str(here / 'vu_core.cpp')], check=True)

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
old = '"' + str(vuaot / 'game-obj' / 'vu_core.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj / 'vu_core.obj') + '"')
assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-kickbulk.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-kickbulk.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-kickbulk.')
out = here / 'kickbulk-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-kickbulk.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-kickbulk.exe')

# Launcher: a header for this build, then run-titlesimd-test.cmd with the runner override changed.
base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-kickbulk.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster XGKICK catch-up (claude-kickbulk): the titlesimd build (run-titlesimd-test.cmd), but',
    'rem   while a translated VU1 program runs, its XGKICK transfer to the GS copies runs of qwords',
    'rem   instead of stepping one VU cycle at a time. Same packets on the same cycles.',
    'rem   PS2X_VU1_KICK_BULK=0 (or --no-kick-bulk) = one cycle at a time again.',
    'set "PS2X_VU1_KICK_BULK="',
    'if /i "%~1"=="--no-kick-bulk" set "PS2X_VU1_KICK_BULK=0"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-kickbulk-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-kickbulk-test.cmd')
