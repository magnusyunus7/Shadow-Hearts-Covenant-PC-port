# build.py: this folder's GS_CPU_BACKEND.obj, GS_FRONTEND.obj, gsbench-presfast.exe and prestest.exe
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import shutil, subprocess
here = Path(__file__).resolve().parent; work = here.parent; proto = work / 'vulkan-prototype'; ring = work / 'claude-clutring'
def cl(a):
    r = subprocess.run(['cl', *a], cwd=here, capture_output=True, text=True); return r.returncode, r.stdout + r.stderr
(here / 'GS_FRONTEND.rsp').write_text((ring / 'GS_FRONTEND.rsp').read_text())
(here / 'GS_CPU_BACKEND.rsp').write_text((proto / 'textured' / 'GS_CPU_BACKEND.rsp').read_text())
t = (proto / 'textured' / 'GS_CPU_BACKEND.rsp').read_text()
assert t.count('GS_CPU_BACKEND') == 3
(here / 'prestest.rsp').write_text(t.replace('/FoGS_CPU_BACKEND.obj', '/Foprestest.obj').replace('/FdGS_CPU_BACKEND.pdb', '/Fdprestest.pdb').replace('GS_CPU_BACKEND.cpp', 'prestest.cpp'))
with ThreadPoolExecutor(3) as ex:
    rs = list(ex.map(cl, ([f'/I{proto / "textured"}', '@GS_CPU_BACKEND.rsp', '/arch:AVX2'],
                          [f'/I{ring / "inc"}', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{proto / "game"}', '@GS_FRONTEND.rsp'],
                          [f'/I{proto / "textured"}', '@prestest.rsp'])))
(here / 'build.log').write_text('\n'.join(r[1] for r in rs))
if any(r[0] for r in rs): print('\n'.join(l for r in rs for l in r[1].split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
link = (work / 'claude-gsown' / 'link_bench.cmd').read_text()
for name, main in (('gsbench-presfast', None), ('prestest', here / 'prestest.obj')):
    s = link.replace('cd /d "%~dp0"', f'cd /d "{here}"').replace('%~dp0..', str(work))
    if main: s = s.replace('%WORK%\\claude-gstitle\\gsbench.obj', str(main))
    (here / 'link.cmd').write_text(s)
    r = subprocess.run(['cmd', '/c', str(here / 'link.cmd'), str(here / 'GS_FRONTEND.obj'), str(here / 'GS_CPU_BACKEND.obj'), name], capture_output=True, text=True)
    print(r.stdout.strip()[-1500:])
