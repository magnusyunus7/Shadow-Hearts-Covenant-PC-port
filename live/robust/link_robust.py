# link_robust.py: ps2EntryRunner.vulkan-robust.exe = the gsown build with this folder's four objects
# (patch_robust.py, compiled by build_robust.cmd), and run-robust-test.cmd on top of run-gsown-test.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rsp = (work / 'claude-gsown' / 'gsown-link.rsp').read_text()
for old, new in ((work / 'claude-safety' / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (work / 'vulkan-prototype' / 'batched' / 'gpu_replay.obj', here / 'gpu_replay.obj'),
                 (work / 'claude-stickfix' / 'ps2_pad.obj', here / 'ps2_pad.obj'),
                 (work / 'claude-safety' / 'LibC.obj', here / 'LibC.obj')):
    o = f'"{old}"'
    assert rsp.count(o) == 1, o
    rsp = rsp.replace(o, f'"{new}"')
assert rsp.count('vu-gs-gsown.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-gsown.') >= 3
shutil.copyfile(game / 'vu-gs-gsown.pgd', game / 'vu-gs-robust.pgd')
rsp = rsp.replace('vu-gs-gsown.pgd', 'vu-gs-robust.pgd').replace('ps2EntryRunner.vulkan-gsown.', 'ps2EntryRunner.vulkan-robust.')
out = here / 'robust-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-robust.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-robust.exe')

base = (game / 'run-gsown-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsown.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Rare failures (claude-robust): run-gsown-test.cmd, but a graphics device failure or a game error\n'
               'rem   shows a message box instead of closing the window silently, the pad reads as released while\n'
               'rem   the window is minimized, and the opening text window keeps texts longer than 255 characters.\n'
               'rem   --robust-old = as before. PS2X_ERROR_BOX=0 = no message box (unattended runs).\n'
               'for %%a in (%*) do if /i "%%~a"=="--robust-old" set "PS2X_ROBUST_OLD=1"\n'
               'rem Everything below is run-gsown-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('gsown', 'robust'))
(game / 'run-robust-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-robust-test.cmd')
