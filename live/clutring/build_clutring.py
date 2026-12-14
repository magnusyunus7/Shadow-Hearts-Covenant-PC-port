# build_clutring.py: GS_FRONTEND.obj from patch_clutring.py, an offline gsbench with it (gsbench-clutring.exe,
# for the scene replays), and ps2EntryRunner.vulkan-clutring.exe = the vu16m build with this GS_FRONTEND.obj,
# plus run-clutring-test.cmd on top of run-vu16m-test.cmd (--clut-wait = PS2X_GS_CLUT_SKIP=0 and PS2X_GS_CLUT_FORWARD=0).
# Run from build_clutring.cmd (Visual Studio x64 tools).
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
proto = work / 'vulkan-prototype'
subprocess.run([sys.executable, '-I', str(here / 'patch_clutring.py')], check=True)
rsp = (work / 'claude-ownz' / 'GS_FRONTEND.rsp').read_text()
(here / 'GS_FRONTEND.rsp').write_text(rsp)
r = subprocess.run(['cl', f'/I{here / "inc"}', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{game}', '@GS_FRONTEND.rsp'],
                   cwd=here, capture_output=True, text=True)
(here / 'build.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-4000:]); raise SystemExit(1)
obj = here / 'GS_FRONTEND.obj'
backend = work / 'claude-ownz' / 'GS_CPU_BACKEND.obj'
if '--no-bench' not in sys.argv:
    r = subprocess.run(['cmd', '/c', str(work / 'claude-gsown' / 'link_bench.cmd'), str(obj), str(backend), 'gsbench-clutring'],
                       capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0:
        print(r.stderr[-2000:]); raise SystemExit(1)
    for n in ('gsbench-clutring.exe', 'gsbench-clutring.map', 'link-gsbench-clutring.log'):
        shutil.move(str(work / 'claude-gsown' / n), str(here / n))

base, name = 'vu16m', 'clutring'
rsp = (work / 'claude-musicfix' / f'{base}-link.rsp').read_text()
old_obj = '"' + str(work / 'claude-ownz' / 'GS_FRONTEND.obj') + '"'
assert rsp.count(old_obj) == 1
rsp = rsp.replace(old_obj, '"' + str(obj) + '"')
assert rsp.count(f'vu-gs-{base}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{base}.') >= 3
shutil.copyfile(game / f'vu-gs-{base}.pgd', game / f'vu-gs-{name}.pgd')
rsp = rsp.replace(f'vu-gs-{base}.pgd', f'vu-gs-{name}.pgd').replace(f'ps2EntryRunner.vulkan-{base}.', f'ps2EntryRunner.vulkan-{name}.')
out = here / f'{name}-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')

raw = (game / f'run-{base}-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
nl = '\r\n'
lines = raw.split('\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = nl.join(lines[2:])
old_exe = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base}.exe"'
assert body.count(old_exe) == 1
body = body.replace(old_exe, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"')
head = ['@echo off', 'setlocal',
        f'rem Fewer palette waits (claude-clutring): run-{base}-test.cmd, but the drawing thread loads the palette',
        'rem   itself: a palette just uploaded to the memory queued drawing still writes is taken from the upload,',
        'rem   instead of waiting for all queued drawing; anything else waits as before.',
        'rem   --clut-wait = as before.',
        'set "PS2X_GS_CLUT_SKIP="',
        'set "PS2X_GS_CLUT_FORWARD="',
        'for %%a in (%*) do if /i "%%~a"=="--clut-wait" set "PS2X_GS_CLUT_SKIP=0"',
        'for %%a in (%*) do if /i "%%~a"=="--clut-wait" set "PS2X_GS_CLUT_FORWARD=0"',
        f'rem Everything below is run-{base}-test.cmd.']
(game / f'run-{name}-test.cmd').write_bytes(nl.join(head + [body]).encode('ascii'))
print('Wrote', game / f'run-{name}-test.cmd')
