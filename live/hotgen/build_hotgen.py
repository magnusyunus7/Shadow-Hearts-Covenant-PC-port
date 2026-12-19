# build_hotgen.py [ab]: ps2EntryRunner.vulkan-hotgen.exe = the ringskip build plus hotgen.py's functions (gen/), hot_slow.cpp,
# hot_swap.cpp and a runtime with ps2x_overlay::exchange(). ab: the test build that switches them on and off every second.
import re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
here = Path(__file__).resolve().parent
work, obj = here.parent, here / 'obj'
game = work / 'vulkan-prototype' / 'game'
ab = sys.argv[1:] == ['ab']
subprocess.run([sys.executable, '-I', str(here / 'patch_exchange.py')], check=True)
shutil.copyfile(work / 'claude-robust' / 'live_probe.h', here / 'live_probe.h')
rsp = (work / 'claude-gamefast' / 'runtime-compile.rsp').read_text()
assert rsp.count('claude-gamefast') == 3
runtime = rsp.replace('claude-gamefast\\gamefast-runtime.pdb', 'claude-hotgen\\hotgen-runtime.pdb').replace('claude-gamefast', 'claude-hotgen').replace('/I. ', f'/I. /I"{work / "claude-gamefast"}" ', 1)
base = (work / 'claude-inline' / 'compile.rsp').read_text().split('\n')[0]  # how the game's own files are compiled, without the precompiled header
for p, r in ((r' /(Yu|Fp|Fo|Fd)"[^"]*"', ''), (r' /FI\S*CMAKE_PCH\.HXX', ''), (r' /FI"[^"]*"', '')):
    base = re.sub(p, r, base)
base = base.replace(' /MP4', '').replace(' /FS', '') + f' /FI"ps2_runtime.h" /I"{here.as_posix()}" /FI"{(work / "claude-nolog" / "nolog.h").as_posix()}" /FI"{(work / "claude-inline" / "inline.h").as_posix()}"'
headers = (here / 'hot.h').stat().st_mtime
jobs = [(obj / (p.stem + '.obj'), p, f'{base} /Fo"{(obj / (p.stem + ".obj")).as_posix()}" "{p.as_posix()}"', here) for p in [*sorted((here / 'gen').glob('hot_*.cpp')), here / 'hot_slow.cpp', here / 'hot_swap.cpp']]
jobs.append((here / 'PS2_RUNTIME_FUSION.obj', here / 'ps2_runtime_fusion.cpp', runtime, game))
def run(j):
    out, src, text, cwd = j
    if out.exists() and out.stat().st_mtime > max(src.stat().st_mtime, headers) and src.name != 'ps2_runtime_fusion.cpp':
        return src.name, 0, ''
    r = obj / (src.stem + '.rsp'); r.write_text(text)
    q = subprocess.run(['cl', f'@{r}'], capture_output=True, text=True, cwd=cwd)
    return src.name, q.returncode, q.stdout + q.stderr
if not (ab and (here / 'PS2_RUNTIME_FUSION.obj').exists()):
    with ThreadPoolExecutor(4) as ex:
        bad = [r for r in ex.map(run, jobs) if r[1]]
    for n, c, s in bad:
        print(n, '\n'.join(l for l in s.split('\n') if 'error' in l)[:2000])
    if bad:
        raise SystemExit(1)
extra = ' '.join(f'"{j[0]}"' for j in jobs[:-1])
base, name = 'ringskip', 'hotgenab' if ab else 'hotgen'
rsp = (work / 'claude-ringskip' / 'ringskip-link.rsp').read_text()
swap = [(work / 'claude-gamefast' / 'PS2_RUNTIME_FUSION.obj', f'"{here / "PS2_RUNTIME_FUSION.obj"}" {extra}')]
if ab:
    inc = 'C:/shc/port/out/dbg'
    subprocess.run(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', '/DNOMINMAX', '/IC:/shc/port/ps2xRuntime/include', '/IC:/shc/port/ps2xRuntime/src/lib/Kernel', '/IC:/shc/port/ps2xIOP/include',
                    f'/I{inc}/_deps/raylib-src/src', f'/I{inc}/ThirdParty/ffmpeg-prefix/src/ffmpeg_external/include', 'animname.cpp'], cwd=here / 'ab', check=True)
    swap.append((work / 'claude-animname' / 'animname.obj', f'"{here / "ab" / "animname.obj"}"'))
for a, b in swap:
    assert rsp.count(f'"{a}"') == 1, a
    rsp = rsp.replace(f'"{a}"', b)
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
