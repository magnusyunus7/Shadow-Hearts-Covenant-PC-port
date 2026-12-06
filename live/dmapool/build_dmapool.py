# Builds ps2EntryRunner.vulkan-dmapool.exe: the titlesimd build with this folder's PS2_MEMORY.obj
# (patch_dmapool.py: DMA buffers for the VU1/GIF worker are reused; PS2X_DMA_POOL=0 = off), and
# writes run-dmapool-test.cmd next to it. Run from build_dmapool.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_dmapool.py')], check=True)
subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
old = '"' + str(work / 'claude-eetimer2' / 'PS2_MEMORY.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(here / 'PS2_MEMORY.obj') + '"')
assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-dmapool.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-dmapool.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-dmapool.')
out = here / 'dmapool-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-dmapool.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-dmapool.exe')

# Launcher: a header for this build, then run-titlesimd-test.cmd with the runner override changed.
base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-dmapool.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Reused DMA buffers (claude-dmapool): the titlesimd build (run-titlesimd-test.cmd), but the',
    'rem   buffers that carry DMA data from the game thread to the VU1/GIF worker are reused instead',
    'rem   of being taken from and given back to Windows for every transfer. Same data.',
    'rem   PS2X_DMA_POOL=0 (or --no-pool) = old code.',
    'set "PS2X_DMA_POOL="',
    'if /i "%~1"=="--no-pool" set "PS2X_DMA_POOL=0"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-dmapool-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-dmapool-test.cmd')
