# build_musicfade.py [test]: ps2EntryRunner.vulkan-musicfade.exe = the animname build plus musicfade.obj;
# with run-musicfade-test.cmd / run-musicfade-disc2.cmd. Run from build_musicfade.cmd.
import sys
from pathlib import Path
import shutil, subprocess
test = len(sys.argv) > 1 and sys.argv[1] == 'test'
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rt = Path('C:/shc/port/ps2xRuntime')
build = Path('C:/shc/port/out/dbg')
subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/DNOMINMAX',
                '/I' + str(rt / 'include'), '/I' + str(rt / 'src' / 'lib' / 'Kernel'),
                '/I' + str(Path('C:/shc/port/ps2xIOP/include')), '/I' + str(build / '_deps' / 'raylib-src' / 'src'),
                '/I' + str(build / 'ThirdParty/ffmpeg-prefix/src/ffmpeg_external/include'),
                *(['/DFADE_TEST', '/I' + str(work / 'vulkan-prototype' / 'game' / 'battle-assist'), '/Fofadetest.obj'] if test else []), 'musicfade.cpp'], cwd=here, check=True)
base, name = 'animname', 'fadetest' if test else 'musicfade'
rsp = (work / 'claude-animname' / 'animname-link.rsp').read_text()
anchor = '"' + str(work / 'claude-albumfix' / 'albumfix.obj') + '"'
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + '\n"' + str(here / ('fadetest.obj' if test else 'musicfade.obj')) + '"')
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
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
