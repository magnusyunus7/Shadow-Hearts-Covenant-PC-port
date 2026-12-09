# Builds ps2EntryRunner.vulkan-steady.exe: the smooth build with this folder's
# PS2_RUNTIME_FUSION.obj (patch_frames.py), EeScheduler.obj (patch_sched.py) and GS_FRONTEND.obj
# (patch_flipq.py).
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
heapfast = work / 'claude-heapfast'
timing = work / 'claude-timing'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_frames.py')], check=True)
subprocess.run(['py', '-3.13', '-I', str(here / 'patch_sched.py')], check=True)
subprocess.run(['py', '-3.13', '-I', str(here / 'patch_flipq.py')], check=True)
subprocess.run(['py', '-3.13', '-I', str(here / 'patch_mem.py')], check=True)
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)
# GS_FRONTEND.obj: claude-present's compile line, run here on the patched copy.
present = work / 'claude-present'
proto = work / 'vulkan-prototype'
shutil.copyfile(present / 'GS_FRONTEND.rsp', here / 'GS_FRONTEND.rsp')
subprocess.run(['cl', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{proto / "game"}', '@GS_FRONTEND.rsp'],
               cwd=here, check=True)
shutil.copyfile(heapfast / 'live_probe.h', here / 'live_probe.h')

rt = (heapfast / 'runtime-compile.rsp').read_text()
for old, new in ((heapfast / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (heapfast / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
                 (heapfast / 'heapfast-runtime.pdb', here / 'steady-runtime.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

flags = (timing / 'scheduler-compile.rsp').read_text().split('\n')[0]
flags, k = re.subn(r'/Fo"[^"]*"', lambda _: '/Fo"' + str(here / 'EeScheduler.obj') + '"', flags)
assert k == 1
flags, k = re.subn(r'/Fd"[^"]*"', lambda _: '/Fd"' + str(here / 'scheduler.pdb') + '"', flags)
assert k == 1
flags += ' /I"' + str(timing) + '"'
rsp = here / 'scheduler-compile.rsp'
rsp.write_text(flags + '\n"' + str(here / 'EeScheduler.cpp') + '"\n', encoding='ascii')
subprocess.run(['cl', f'@{rsp}'], check=True, cwd=here)

link = (work / 'claude-smoothaudio' / 'smooth-link.rsp').read_text()
for old_obj, new_obj in ((heapfast / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                         (timing / 'EeScheduler.obj', here / 'EeScheduler.obj'),
                         (work / 'claude-present' / 'GS_FRONTEND.obj', here / 'GS_FRONTEND.obj'),
                         (work / 'claude-rtsmooth' / 'PS2_MEMORY.obj', here / 'PS2_MEMORY.obj')):
    old = f'"{old_obj}"'
    assert link.count(old) == 1, old
    link = link.replace(old, f'"{new_obj}"')
assert link.count('vu-gs-smooth.pgd') == 1
shutil.copyfile(game / 'vu-gs-smooth.pgd', game / 'vu-gs-steady.pgd')
link = link.replace('vu-gs-smooth.pgd', 'vu-gs-steady.pgd')
assert link.count('ps2EntryRunner.vulkan-smooth.') >= 3
link = link.replace('ps2EntryRunner.vulkan-smooth.', 'ps2EntryRunner.vulkan-steady.')
out = here / 'steady-link.rsp'
out.write_text(link, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-steady.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-steady.exe')

# run-steady-test.cmd: run-smooth-test.cmd with this exe and the switches of this build.
base = (game / 'run-smooth-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = '\r\n'.join(lines[2:])
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-smooth.exe"'
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-steady.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Every game frame on screen, evenly (claude-steady): run-smooth-test.cmd, but each frame the game',
    'rem   flips to waits in the GS frontend until the window has shown it (before, about 1 in 10 was',
    'rem   lost in busy scenes and the rest were shown up to a host frame late).',
    'rem   --flipq-old = old presentation (newest snapshot only).',
    'rem   --pace-display = also hold frames to show them at the spacing of their vblanks.',
    'rem   PS2X_PACE=1 = eased vblank pacing (tried, no gain); PS2X_VBLANK_MAX_DEBT_US = debt limit in us.',
    'set "PS2X_FLIP_QUEUE="',
    'set "PS2X_FRAME_PACE=0"',
    'set "PS2X_PACE="',
    'set "PS2X_VBLANK_MAX_DEBT_US="',
    'for %%a in (%*) do if /i "%%~a"=="--flipq-old" set "PS2X_FLIP_QUEUE=0"',
    'for %%a in (%*) do if /i "%%~a"=="--pace-display" set "PS2X_FRAME_PACE="',
    'rem Everything below is run-smooth-test.cmd.',
]
(game / 'run-steady-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-steady-test.cmd')
