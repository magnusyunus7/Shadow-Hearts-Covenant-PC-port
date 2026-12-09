# Builds ps2EntryRunner.vulkan-darkbat.exe: the nolog2 build with three more translated VU1 programs,
# the dark-area battle's 0x01e8 programs that ran in the interpreter (merge.py -> programs.cpp), and
# writes run-darkbat-test.cmd on top of run-nolog2-test.cmd with Timer 0's real-time catch-up off by
# default (--catchup = on, as before).
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vu1v2 = work / 'claude-vu1v2'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
includes = ['/I', str(vu1v2), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
obj = here / 'darkbat_programs.obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(obj), str(here / 'programs.cpp')], check=True)

rsp = (work / 'claude-nolog' / 'nolog-link.rsp').read_text()
old = '"' + str(vu1v2 / 'vu1v2_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-nolog2.pgd') == 1
shutil.copyfile(game / 'vu-gs-nolog2.pgd', game / 'vu-gs-darkbat.pgd')
rsp = rsp.replace('vu-gs-nolog2.pgd', 'vu-gs-darkbat.pgd')
assert rsp.count('ps2EntryRunner.vulkan-nolog2.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-nolog2.', 'ps2EntryRunner.vulkan-darkbat.')
out = here / 'darkbat-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-darkbat.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-darkbat.exe')

base = (game / 'run-nolog2-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = '\r\n'.join(lines[2:])
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-nolog2.exe"'
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-darkbat.exe"')
old_rt = 'set "PS2X_EE_TIMER_REALTIME="'
assert body.count(old_rt) == 1
body = body.replace(old_rt, 'set "PS2X_EE_TIMER_REALTIME=%DARKBAT_REALTIME%"')
header = [
    '@echo off',
    'setlocal',
    'rem Dark-area battles (claude-darkbat): run-nolog2-test.cmd plus three translated VU1 programs that the',
    'rem   battles after the lantern ran in the interpreter (12-17 fps). Also: Timer 0 no longer races ahead',
    'rem   to catch up after a slowdown (PS2X_EE_TIMER_REALTIME=0): a slow stretch plays slower instead of',
    'rem   speeding up afterwards. --catchup = real-time catch-up on again (as in run-nolog2-test.cmd).',
    'set "DARKBAT_REALTIME=0"',
    'for %%a in (%*) do if /i "%%~a"=="--catchup" set "DARKBAT_REALTIME="',
    'rem Everything below is run-nolog2-test.cmd.',
]
(game / 'run-darkbat-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-darkbat-test.cmd')
