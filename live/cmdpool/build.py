"""run.cmd build.py: ps2EntryRunner.vulkan-cmdpool.exe = the prio build with GS_FRONTEND.obj and GS_CPU_BACKEND.obj from patch_pool.py, and gsbench-cmdpool.exe
run.cmd build.py ab: ps2EntryRunner.vulkan-cmdpoolab.exe, the test program of patch_pool.py"""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import shutil, subprocess, sys
here = Path(__file__).resolve().parent; work = here.parent; proto = work / 'vulkan-prototype'; game = proto / 'game'; ring = work / 'claude-clutring'
ab = sys.argv[1:] == ['ab']; suf = '_ab' if ab else ''
subprocess.run([sys.executable, '-I', str(here / 'patch_pool.py')], check=True)
for f in ('GS_FRONTEND.rsp', 'GS_CPU_BACKEND.rsp'): 
    (here / f).write_text((work / 'claude-presfast' / f).read_text().replace(f'/Fo{f[:-4]}.obj', f'/Fo{f[:-4]}{suf}.obj').replace(f'/Fd{f[:-4]}.pdb', f'/Fd{f[:-4]}{suf}.pdb'))
D = ['/DCMDPOOL_AB'] if ab else []
def cl(a):
    r = subprocess.run(['cl', *a], cwd=here, capture_output=True, text=True); return r.returncode, r.stdout + r.stderr
with ThreadPoolExecutor(2) as ex:
    rs = list(ex.map(cl, ([f'/I{proto / "textured"}', '@GS_CPU_BACKEND.rsp', '/arch:AVX2', *D],
                          [f'/I{ring / "inc"}', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{game}', '@GS_FRONTEND.rsp', *D])))
(here / 'build.log').write_text('\n'.join(r[1] for r in rs))
if any(r[0] for r in rs): print('\n'.join(l for r in rs for l in r[1].split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
base, name = 'prio', 'cmdpoolab' if ab else 'cmdpool'
rsp = (work / 'claude-prio' / 'prio-link.rsp').read_text()
for o in ('GS_FRONTEND.obj', 'GS_CPU_BACKEND.obj'):
    anchor = str(work / 'claude-presfast' / o)
    assert rsp.count(anchor) == 1, anchor
    rsp = rsp.replace(anchor, str(here / o.replace('.obj', suf + '.obj')))
assert rsp.count(f'vu-gs-{base}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{base}.') >= 3
shutil.copyfile(game / f'vu-gs-{base}.pgd', game / f'vu-gs-{name}.pgd')
rsp = rsp.replace(f'vu-gs-{base}.pgd', f'vu-gs-{name}.pgd').replace(f'ps2EntryRunner.vulkan-{base}.', f'ps2EntryRunner.vulkan-{name}.')
out = here / f'{name}-link.rsp'; out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
if not ab:
    link = (work / 'claude-gsown' / 'link_bench.cmd').read_text().replace('cd /d "%~dp0"', f'cd /d "{here}"').replace('%~dp0..', str(work))
    (here / 'link.cmd').write_text(link)
    r = subprocess.run(['cmd', '/c', str(here / 'link.cmd'), str(here / 'GS_FRONTEND.obj'), str(here / 'GS_CPU_BACKEND.obj'), 'gsbench-cmdpool'], capture_output=True, text=True)
    print(r.stdout.strip()[-800:])
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
src = (game / f'run-{base}-test.cmd').read_bytes().decode('ascii')
old = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base}.exe"'
assert src.count(old) == 1
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
