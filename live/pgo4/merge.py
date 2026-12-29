"""run.cmd merge.py [battle=40] [field=80] [title=5] [menu=3]: counts from play (pgc, weight 1, only one part of booting) and from the captures (rq) into
merged/oldprof.pgd. The numbers: thousand million counted instructions wanted from all captures of a kind together, the same share for every capture of a kind
(whole-number weights, at least 1). Prints how much each part brings."""
import sys,subprocess,shutil,re
from pathlib import Path
H=Path(__file__).resolve().parent; G=H.parent/'vulkan-prototype'/'game'; want=dict(battle=40,field=80,title=5,menu=3)
want.update((a.split('=')[0],float(a.split('=')[1])) for a in sys.argv[1:]); M=H/'merged'; P=M/'oldprof.pgd'
M.mkdir(exist_ok=True); shutil.copyfile(G/'vu-gs-pgo4.pgd',P)
def dyn():
    o=subprocess.run(['pgomgr','/summary',str(P)],capture_output=True,text=True).stdout; m=re.search(r'Dynamic instructions:\s*(\d+)',o); return int(m[1]) if m else 0
last=0
def add(f,k):
    global last; r=subprocess.run(['pgomgr',f'/merge:{k}',str(f),str(P)],capture_output=True,text=True); o=r.stdout+r.stderr; n=dyn()
    print('%-40s x%d  +%.1f G  %s'%(str(f.relative_to(H)),k,(n-last)/1e9,' '.join(l[:150] for l in o.split('\n') if 'error' in l.lower() or 'warn' in l.lower())),flush=True); last=n
boot=False
for f in sorted((H/'pgc').glob('*.pgc')):
    if f.name.endswith('-boot.pgc'):
        if boot: continue
        boot=True
    add(f,1)
kind=lambda f:{'field':'field','title':'title','dmenu':'menu'}.get(f.parent.name.rsplit('-',1)[0],'battle')
R=sorted((H/'rq').glob('*/*.pgc')); num={k:sum(kind(f)==k for f in R) for k in want}; T=M/'one.pgd'
for f in R:
    shutil.copyfile(G/'vu-gs-pgo4.pgd',T); subprocess.run(['pgomgr','/merge',str(f),str(T)],capture_output=True)
    m=re.search(r'Dynamic instructions:\s*(\d+)',subprocess.run(['pgomgr','/summary',str(T)],capture_output=True,text=True).stdout); one=int(m[1])/1e9
    add(f,max(1,round(want[kind(f)]/num[kind(f)]/max(one,1e-3))))
T.unlink(missing_ok=True); print('merged',P,P.stat().st_size)
