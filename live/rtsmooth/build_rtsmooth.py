# Builds ps2EntryRunner.vulkan-rtsmooth.exe: the iopscan build with this folder's PS2_MEMORY.obj
# (smoothed Timer 0 pacing, patch_rt.py), and writes run-rtsmooth-test.cmd on top of
# run-timerbatch-test.cmd. Run from build_rtsmooth.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_rt.py')], check=True)
shutil.copyfile(work / 'claude-gtlite' / 'live_probe.h', here / 'live_probe.h')
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

rsp = (work / 'claude-iopscan' / 'iopscan-link.rsp').read_text()
old = f'"{work / "claude-heapfast" / "PS2_MEMORY.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "PS2_MEMORY.obj"}"')
assert rsp.count('vu-gs-iopscan.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopscan.pgd', game / 'vu-gs-rtsmooth.pgd')
rsp = rsp.replace('vu-gs-iopscan.pgd', 'vu-gs-rtsmooth.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopscan.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopscan.', 'ps2EntryRunner.vulkan-rtsmooth.')
out = here / 'rtsmooth-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-rtsmooth.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-rtsmooth.exe')

base = (game / 'run-timerbatch-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopscan.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-rtsmooth.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Gentler game clock catch-up (claude-rtsmooth): run-timerbatch-test.cmd, but when the emulator',
    'rem   falls behind, Timer 0 (ring hand, battle motion, menu cursors) follows a running average instead',
    'rem   of jumping every 0.1 s, so the game clock no longer runs in spurts. PS2X_EE_TIMER_RT_SMOOTH=0 (or',
    'rem   --no-smooth) = old.',
    'set "PS2X_EE_TIMER_RT_SMOOTH="',
    'if /i "%~1"=="--no-smooth" set "PS2X_EE_TIMER_RT_SMOOTH=0"',
    'rem Everything below is run-timerbatch-test.cmd.',
]
(game / 'run-rtsmooth-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-rtsmooth-test.cmd')
