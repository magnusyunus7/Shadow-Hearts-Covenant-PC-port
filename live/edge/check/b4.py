"""b4.py front|cpu <source> <name>: compiles as claude-pgo4/build_pgo4.py does -> o4/<name>.obj, place taken from claude-pgo4's object (samename.py)
b4.py link <front obj> <cpu obj> <out> [pace]: replay program with a fresh copy of claude-pgo4/merged/oldprof.pgd"""
from pathlib import Path
import shutil,subprocess,sys,re,time
h=Path(__file__).resolve().parent; W=h.parent; P=W/'vulkan-prototype'; (h/'o4').mkdir(exist_ok=True)
def quiet():
    while (W/'claude-stab'/'QUIET').exists(): time.sleep(5)
if sys.argv[1]=='link':
    f,c,o=sys.argv[2:5]; pace={'pace':'link_pace.cmd','race':'link_race.cmd'}.get(sys.argv[5] if len(sys.argv)>5 else '','link_bench.cmd'); quiet(); shutil.copyfile(W/'claude-pgo4'/'merged'/'oldprof.pgd',h/'oldprof.pgd')
    r=subprocess.run(['cmd','/c',str(h/pace),str((h/f).resolve()),str((h/c).resolve()),o,'/USEPROFILE'],capture_output=True,text=True); print(r.stdout[-200:].strip())
    print([l[:95] for l in (h/f'link-{o}.log').read_text(errors='replace').split('\n') if 'instructions (' in l]); raise SystemExit
part,src,name=sys.argv[1:4]; fn={'front':'GS_FRONTEND.cpp','cpu':'GS_CPU_BACKEND.cpp'}[part]; d=h/'o4'/part; d.mkdir(exist_ok=True)
args={'front':[f'/I{W/"claude-clutring"/"inc"}',f'/I{P/"batched"}',f'/I{P/"include"}',f'/I{P/"game"}'],'cpu':[f'/I{P/"textured"}','/arch:AVX2']}[part]
old=W/'claude-pgo4'/'src'/part; shutil.copyfile(old/'o.rsp',d/'o.rsp'); shutil.copyfile(h/src,d/fn); obj=d/fn.replace('.cpp','.obj'); quiet()
r=subprocess.run(['cl',*args,'/experimental:deterministic',f'/pathmap:{str(d).lower()}=c:\\shcsrc',f'/Fo{obj.name}','@o.rsp'],cwd=d,capture_output=True,text=True)
if r.returncode: print('\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
print(subprocess.run([sys.executable,'-I',str(h/'samename2.py'),str(obj),str(old/obj.name)],capture_output=True,text=True).stdout); shutil.copyfile(obj,h/'o4'/(name+'.obj'))
