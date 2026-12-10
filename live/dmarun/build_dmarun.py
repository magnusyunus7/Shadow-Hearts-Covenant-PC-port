# Builds ps2EntryRunner.vulkan-dmarun.exe: the libid build with this folder's PS2_MEMORY.obj
# (patch_dmarun.py on claude-steady's PS2_MEMORY.cpp, compiled with the game folder's PS2_MEMORY.rsp
# as claude-steady did; PS2X_DMA_RUN=0 = libid), and writes run-dmarun-test.cmd on top of
# run-libid-test.cmd. Run from build_dmarun.cmd (--compile-only: just the object).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run([sys.executable, '-I', str(here / 'patch_dmarun.py')], check=True)
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-libid' / 'libid-link.rsp').read_text()
old = '"' + str(work / 'claude-steady' / 'PS2_MEMORY.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_MEMORY.obj') + '"')
assert rsp.count('vu-gs-libid.pgd') == 1
shutil.copyfile(game / 'vu-gs-libid.pgd', game / 'vu-gs-dmarun.pgd')
rsp = rsp.replace('vu-gs-libid.pgd', 'vu-gs-dmarun.pgd')
assert rsp.count('ps2EntryRunner.vulkan-libid.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-libid.', 'ps2EntryRunner.vulkan-dmarun.')
out = here / 'dmarun-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-dmarun.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-dmarun.exe')

base = (game / 'run-libid-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-libid.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-dmarun.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Fewer DMA copy calls (claude-dmarun): run-libid-test.cmd, but a chain DMA copies contiguous tag',
          'rem   and payload bytes in one go instead of one call per piece. Same bytes in the same order.',
          'rem   --dmarun-old = one copy per piece, --dmarun-check = both, compared.',
          'set "PS2X_DMA_RUN="',
          'for %%a in (%*) do if /i "%%~a"=="--dmarun-old" set "PS2X_DMA_RUN=0"',
          'for %%a in (%*) do if /i "%%~a"=="--dmarun-check" set "PS2X_DMA_RUN=2"',
          'rem Everything below is run-libid-test.cmd.']
(game / 'run-dmarun-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-dmarun-test.cmd')
