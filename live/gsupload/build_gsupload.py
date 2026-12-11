# Builds ps2EntryRunner.vulkan-gsupload.exe: the logasync build with this folder's GS_FRONTEND.obj
# (patch_ring.py) and GS_CPU_BACKEND.obj (patch_back.py; compile both first with build_back.cmd), and writes run-gsupload-test.cmd on top of
# run-logasync-test.cmd. "uncap" = also a benchmark build without real-time pacing (no launcher).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'


def link(src_rsp, src, dst):
    rsp = src_rsp.read_text()
    old = '"' + str(work / 'claude-steady' / 'GS_FRONTEND.obj') + '"'
    assert rsp.count(old) == 1
    rsp = rsp.replace(old, '"' + str(here / 'GS_FRONTEND.obj') + '"')
    old = '"' + str(work / 'claude-menusprite' / 'GS_CPU_BACKEND.obj') + '"'
    assert rsp.count(old) == 1
    rsp = rsp.replace(old, '"' + str(here / 'GS_CPU_BACKEND.obj') + '"')
    assert rsp.count(f'vu-gs-{src}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{src}.') >= 3
    shutil.copyfile(game / f'vu-gs-{src}.pgd', game / f'vu-gs-{dst}.pgd')
    rsp = rsp.replace(f'vu-gs-{src}.pgd', f'vu-gs-{dst}.pgd')
    rsp = rsp.replace(f'ps2EntryRunner.vulkan-{src}.', f'ps2EntryRunner.vulkan-{dst}.')
    out = here / f'{dst}-link.rsp'
    out.write_text(rsp, encoding='ascii')
    r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
    (here / f'link-{dst}.log').write_text(r.stdout + r.stderr)
    if r.returncode != 0:
        print(r.stdout[-3000:], r.stderr[-3000:])
        raise SystemExit(r.returncode)
    print('Built', game / f'ps2EntryRunner.vulkan-{dst}.exe')


link(work / 'claude-logasync' / 'logasync-link.rsp', 'logasync', 'gsupload')
if 'uncap' in sys.argv[1:]:
    link(work / 'claude-uncap' / 'l.rsp', 'uncap', 'gsupload-uncap')

base = (game / 'run-logasync-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-logasync.exe"'
assert base.count(old_exe) == 1
assert base.count('set "PS2X_GS_BAND_SHIFT="') == 1
base = base.replace('set "PS2X_GS_BAND_SHIFT="', 'set "PS2X_GS_BAND_SHIFT=3"')
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsupload.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Texture uploads in drawing order (claude-gsupload): run-logasync-test.cmd, but a texture upload or',
          'rem   GPU sprite that has to wait for earlier drawing no longer stops the GS thread: the drawing',
          'rem   helpers do it when they get there.',
          'rem   The helpers also decode a palette once per run of draws instead of once per triangle and',
          'rem   row band, go straight to their own rows, and the bands are 8 rows instead of 4.',
          'rem   --gs-wait = the GS thread waits, as before.',
          'set "PS2X_GS_RING_OPS="',
          'set "PS2X_GS_BLOCK_SPIN="',
          'set "PS2X_GS_PAL_CACHE="',
          'for %%a in (%*) do if /i "%%~a"=="--gs-wait" set "PS2X_GS_RING_OPS=0"',
          'rem Everything below is run-logasync-test.cmd.']
(game / 'run-gsupload-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-gsupload-test.cmd')
