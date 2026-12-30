"""run.cmd build.py front <source.cpp> <name> : front end as claude-pgo4/build_pgo4.py compiles it -> obj/<name>.obj, its profile that of the edge build
run.cmd build.py bench : obj/recbench.obj and obj/rectest.obj
run.cmd build.py link <front name> <bench name> <out> [cpu object] : <out>.exe
Waits before every step while claude-stab/QUIET exists."""
from pathlib import Path
import shutil,subprocess,sys,time
h=Path(__file__).resolve().parent; W=h.parent; P=W/'vulkan-prototype'; O=h/'obj'
def quiet():
    n=0
    while (W/'claude-stab'/'QUIET').exists():
        if n==0: print('waiting for QUIET',flush=True)
        n+=1; time.sleep(5)
def run(a,cwd):
    quiet(); r=subprocess.run(a,cwd=cwd,capture_output=True,text=True)
    if r.returncode: print('\n'.join(l for l in (r.stdout+r.stderr).split('\n') if 'error' in l.lower())[:4000]); raise SystemExit(1)
m=sys.argv[1]
if m=='front':
    d=O/'front'; shutil.copyfile(h/sys.argv[2],d/'GS_FRONTEND.cpp')
    run(['cl',f'/I{W/"claude-clutring"/"inc"}',f'/I{P/"batched"}',f'/I{P/"include"}',f'/I{P/"game"}','/experimental:deterministic',f'/pathmap:{str(d).lower()}=c:\\shcsrc','/FoGS_FRONTEND.obj','@o.rsp'],d)
    r=subprocess.run([sys.executable,'-I',str(h/'samename.py'),str(d/'GS_FRONTEND.obj'),str(O/'edge.obj')],capture_output=True,text=True); print((r.stdout+r.stderr)[:600]); shutil.copyfile(d/'GS_FRONTEND.obj',O/(sys.argv[3]+'.obj'))
elif m=='bench':
    inc=[f'/I{P/"batched"}',r'/IC:\shc\port\ps2xRuntime\include',r'/IC:\shc\port\ps2xRuntime\src\lib\Kernel',r'/IC:\shc\port\ps2xIOP\include',r'/IC:\shc\port\out\dbg\_deps\raylib-src\src']
    for n,x in (('recbench',[]),('rectest',['/DREC_TEST'])): run(['cl','/nologo','/c','/O2','/MD','/EHsc','/arch:AVX2','/std:c++20',*x,*inc,f'/Foobj\\{n}.obj','recbench.cpp'],h); print('compiled',n,flush=True)
elif m=='link':
    f,b,o=sys.argv[2:5]; c=sys.argv[5] if len(sys.argv)>5 else str(O/'cpu.obj'); quiet(); shutil.copyfile(W/'claude-pgo4'/'merged'/'oldprof.pgd',h/'oldprof.pgd')
    r=subprocess.run(['cmd','/c',str(h/'link_rec.cmd'),str(O/(f+'.obj')),c,o,'/USEPROFILE',str(O/(b+'.obj'))],cwd=h,capture_output=True,text=True); print(r.stdout[-300:].strip()); print([l[:95] for l in (h/f'link-{o}.log').read_text(errors='replace').split('\n') if 'instructions (' in l or 'unresolved' in l],flush=True)
