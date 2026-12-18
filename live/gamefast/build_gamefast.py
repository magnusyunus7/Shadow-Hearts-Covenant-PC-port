# build_gamefast.py [link]: ps2EntryRunner.vulkan-gamefast.exe = the musicfade build plus this folder's runtime, timers,
# address check and IOP step (patch_gamefast.py, special_fast.cpp, patch_iopquiet.py). Run from build_gamefast.cmd.
import shutil, subprocess, sys
from pathlib import Path
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
if sys.argv[1:] != ['link']:
    subprocess.run([sys.executable, '-I', str(here / 'patch_gamefast.py')], check=True)
    shutil.copyfile(work / 'claude-robust' / 'live_probe.h', here / 'live_probe.h')
    rsp = (work / 'claude-robust' / 'runtime-compile.rsp').read_text()
    for a, b in (('claude-robust\\PS2_RUNTIME_FUSION.obj', 'claude-gamefast\\PS2_RUNTIME_FUSION.obj'), ('claude-robust\\robust-runtime.pdb', 'claude-gamefast\\gamefast-runtime.pdb'),
                 ('claude-robust\\ps2_runtime_fusion.cpp', 'claude-gamefast\\ps2_runtime_fusion.cpp')):
        assert rsp.count(a) == 1, a
        rsp = rsp.replace(a, b)
    (here / 'runtime-compile.rsp').write_text(rsp)
    subprocess.run(['cl', f'@{here / "runtime-compile.rsp"}'], check=True, cwd=game)
    subprocess.run(['cl', '/I' + str(game), '@' + str(game / 'PS2_MEMORY.rsp')], cwd=here, check=True)
    subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/Zc:inline', '/DNOMINMAX', '/IC:/shc/port/ps2xRuntime/include', '/IC:/shc/port/ps2xRuntime/src/lib/Kernel',
                    '/IC:/shc/port/ps2xIOP/include', '/IC:/shc/port/out/dbg/_deps/raylib-src/src', '/IC:/shc/port/out/dbg/ThirdParty/ffmpeg-prefix/src/ffmpeg_external/include', 'special_fast.cpp'], cwd=here, check=True)
if sys.argv[1:] != ['link']:
    subprocess.run([sys.executable, '-I', str(here / 'patch_iopquiet.py')], check=True)
    port, src = Path('C:/shc/port'), here / 'iopsrc'
    subprocess.run(['cl', '/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}', '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS',
                    '/DNDEBUG', '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR', '/std:c++20', '/bigobj', '/TP', f'/Fo{here / "iop_emulator.obj"}',
                    str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
if sys.argv[1:] == ['compile']:
    raise SystemExit(0)
base, name = 'musicfade', 'gamefast'
rsp = (work / 'claude-musicfade' / 'musicfade-link.rsp').read_text()
for a, b in ((work / 'claude-robust' / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'), (work / 'claude-vu1mt' / 'PS2_MEMORY.obj', here / 'PS2_MEMORY.obj'),
             (work / 'claude-iopaot' / 'iop_emulator.obj', here / 'iop_emulator.obj')):
    assert rsp.count(f'"{a}"') == 1, a
    rsp = rsp.replace(f'"{a}"', f'"{b}"')
first = next(l for l in rsp.splitlines() if l.strip().strip('"').lower().endswith('.obj'))  # special_fast.obj goes before every other object
rsp = rsp.replace(first, '"' + str(here / 'special_fast.obj') + '"\n' + first, 1)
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
# A line in the log for each music stop and its reply, so a lost one can be traced (claude-musicfade).
new = old.replace(base, name) + '\r\nif not defined PS2X_MUSIC_STOP_LOG set "PS2X_MUSIC_STOP_LOG=1"'
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, new).encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
