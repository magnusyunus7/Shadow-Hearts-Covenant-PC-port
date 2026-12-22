"""run.cmd build_pgo3.py train|use: a fresh compiler profile for the bufage build (same objects, same options).

The game was linked with a profile recorded on 2026-11-29 that still fits only 64% of the profiled code; the drawing code has changed most since.
train: ps2EntryRunner.vulkan-pgo3train.exe counts how often each path runs (slow); profile file vu-gs-pgo3.pgd. replay_hook.cpp lets it draw the
       saved captures (replay.sh) for the drawing code; train.sh plays saves with it for the rest.
use:   ps2EntryRunner.vulkan-pgo3.exe, linked with those counts, put together by merge.sh, and its launchers; without the hook."""
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent; work = here.parent; game = work / 'vulkan-prototype' / 'game'
mode = sys.argv[1]; assert mode in ('train', 'use')
name = 'pgo3train' if mode == 'train' else 'pgo3'
rsp = (work / 'claude-bufage' / 'bufage-link.rsp').read_text()
assert rsp.count('/USEPROFILE') == 1 and rsp.count('vu-gs-bufage.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-bufage.') >= 3
rsp = rsp.replace('vu-gs-bufage.pgd', 'vu-gs-pgo3.pgd' if mode == 'train' else 'vu-gs-pgo3use.pgd').replace('ps2EntryRunner.vulkan-bufage.', f'ps2EntryRunner.vulkan-{name}.')
if mode == 'train':
    rsp = rsp.replace('/USEPROFILE', '/GENPROFILE:NOEXACT')
    inc = ['/I' + str(work / 'vulkan-prototype' / 'batched')] + ['/I' + x for x in (r'C:\shc\port\ps2xRuntime\include', r'C:\shc\port\ps2xRuntime\src\lib\Kernel', r'C:\shc\port\ps2xIOP\include', r'C:\shc\port\out\dbg\_deps\raylib-src\src')]
    r = subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', *inc, 'replay_hook.cpp'], cwd=here, capture_output=True, text=True)
    if r.returncode: print(r.stdout[-2000:]); raise SystemExit(1)
    a = str(work / 'claude-bufage' / 'PS2_MEMORY.obj'); assert rsp.count(a) == 1
    q = '"' if f'"{a}"' in rsp else ''; rsp = rsp.replace(q + a + q, q + a + q + '\n' + '"' + str(here / 'replay_hook.obj') + '"')
else: shutil.copyfile(here / 'w6' / 'oldprof.pgd', game / 'vu-gs-pgo3use.pgd')  # merge.sh
out = here / f'{name}-link.rsp'; out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode: print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
for l in (r.stdout + r.stderr).splitlines():
    if 'optimized using' in l or 'profiled functions' in l or 'PG0' in l: print(l[:200])
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
src = (game / 'run-bufage-test.cmd').read_bytes().decode('ascii')
old = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-bufage.exe"'; assert src.count(old) == 1
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
