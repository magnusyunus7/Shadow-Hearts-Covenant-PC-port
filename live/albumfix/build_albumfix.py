# Builds ps2EntryRunner.vulkan-albumfix.exe = the clutring build plus albumfix.obj (screen copies and the album's
# VIF1 screen readback done directly), and run-albumfix-test.cmd / run-albumfix-disc2.cmd. Run from build_albumfix.cmd.
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rt = Path('C:/shc/port/ps2xRuntime')
build = Path('C:/shc/port/out/dbg')
subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/DNOMINMAX',
                '/I' + str(rt / 'include'), '/I' + str(rt / 'src' / 'lib' / 'Kernel'),
                '/I' + str(Path('C:/shc/port/ps2xIOP/include')), '/I' + str(build / '_deps' / 'raylib-src' / 'src'),
                'albumfix.cpp'], cwd=here, check=True)
base, name = 'clutring', 'albumfix'
rsp = (work / 'claude-clutring' / 'clutring-link.rsp').read_text()
anchor = '"' + str(work / 'claude-syncpath' / 'syncpath_nowait.obj') + '"'
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + '\n"' + str(here / 'albumfix.obj') + '"')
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
src = (game / f'run-{base}-test.cmd').read_bytes().decode('ascii')
old = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base}.exe"'
assert src.count(old) == 1
src = src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"')
head = ('@echo off\r\nsetlocal\r\n'
        'rem Album fix (claude-albumfix): run-clutring-test.cmd plus the game\'s screen copies done directly. The album\'s\r\n'
        'rem   photo (a VIF1 screen readback at 0x35A7D0) no longer runs old memory as VIF1 commands, and the ring and\r\n'
        'rem   menu copies wait for queued drawing. PS2X_STORE_READBACK=0 / PS2X_STORE_DIRECT=0 = as before.\r\n')
assert src.startswith('@echo off\r\nsetlocal\r\n')
(game / f'run-{name}-test.cmd').write_bytes((head + src[len('@echo off\r\nsetlocal\r\n'):]).encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nrem Album fix build, starting on disc 2.\r\n'
    'set "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
