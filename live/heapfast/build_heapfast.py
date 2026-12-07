# Builds ps2EntryRunner.vulkan-heapfast.exe: the gsbattle build with this folder's
# PS2_RUNTIME_FUSION.obj (faster guest free, patch_heap.py), and writes run-heapfast-test.cmd.
# Run from build_heapfast.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
gtlite = work / 'claude-gtlite'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_heap.py')], check=True)
shutil.copyfile(gtlite / 'live_probe.h', here / 'live_probe.h')  # included next to the source

rt = (gtlite / 'runtime-compile.rsp').read_text()
for old, new in ((gtlite / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                 (gtlite / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
                 (gtlite / 'gtlite-runtime.pdb', here / 'heapfast-runtime.pdb')):
    assert rt.count(str(old)) == 1, old
    rt = rt.replace(str(old), str(new))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-gsbattle' / 'gsbattle-link.rsp').read_text()
old = f'"{gtlite / "PS2_RUNTIME_FUSION.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "PS2_RUNTIME_FUSION.obj"}"')
assert rsp.count('vu-gs-gsbattle.pgd') == 1
shutil.copyfile(game / 'vu-gs-gsbattle.pgd', game / 'vu-gs-heapfast.pgd')
rsp = rsp.replace('vu-gs-gsbattle.pgd', 'vu-gs-heapfast.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gsbattle.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gsbattle.', 'ps2EntryRunner.vulkan-heapfast.')
out = here / 'heapfast-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-heapfast.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-heapfast.exe')

base = (game / 'run-gsbattle-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsbattle.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-heapfast.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster guest free (claude-heapfast): the gsbattle build (run-gsbattle-test.cmd), but freeing',
    'rem   game memory finds the block by binary search and only merges it with its two neighbours',
    'rem   instead of walking the whole block list twice (7.8% of the game thread in battles).',
    'rem   Same heap layout, same addresses. PS2X_GUEST_HEAP_FAST=0 = old code, =2 = checked mode.',
    'set "PS2X_GUEST_HEAP_FAST="',
    'if /i "%~1"=="--heap-old" set "PS2X_GUEST_HEAP_FAST=0"',
    'rem Everything below is run-gsbattle-test.cmd.',
]
(game / 'run-heapfast-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-heapfast-test.cmd')
