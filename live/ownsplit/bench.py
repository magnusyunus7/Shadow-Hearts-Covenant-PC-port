# bench.py <name>: this folder's GS_FRONTEND.cpp in an offline gsbench-<name>.exe, with claude-ringskip's drawing code
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent; work = here.parent; name = sys.argv[1]
ring = work / 'claude-clutring'; proto = work / 'vulkan-prototype'
(here / 'GS_FRONTEND.rsp').write_text((ring / 'GS_FRONTEND.rsp').read_text())
r = subprocess.run(['cl', f'/I{ring / "inc"}', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{proto / "game"}', '@GS_FRONTEND.rsp'], cwd=here, capture_output=True, text=True)
(here / 'build.log').write_text(r.stdout + r.stderr)
if r.returncode: print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
r = subprocess.run(['cmd', '/c', str(work / 'claude-gsown' / 'link_bench.cmd'), str(here / 'GS_FRONTEND.obj'), str(work / 'claude-ringskip' / 'GS_CPU_BACKEND.obj'), f'gsbench-{name}'], capture_output=True, text=True)
print(r.stdout.strip(), r.stderr[-1000:])
for n in (f'gsbench-{name}.exe', f'gsbench-{name}.map', f'link-gsbench-{name}.log'): shutil.move(str(work / 'claude-gsown' / n), str(here / n))
