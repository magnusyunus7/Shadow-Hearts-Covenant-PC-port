"""priab.py <tag> <exe> <launcher> <maps> <minutes> <busy background threads> [extra]: one running game, its priorities switched from
outside after every [frame:rate] line (5 s) in shuffled blocks: A as it is, B the few threads everything waits for +2, C the whole game
above normal, D both, E as B with the GS worker too, N: the file
ABFILE exists (switches the changes of a test build off), O: it does not. CYC=<thread name>: that thread's processor cycles per picture. AFF=<mask>: only those processor threads. NOJUMP=1: stays
in the save's own place and plays on. Prints vblanks/s and pictures/s per mode."""
import sys,time,subprocess,runpy,os,re,random,collections,statistics as S,ctypes as C
from ctypes import wintypes as T
from pathlib import Path
tag,exe,launcher,mapsf,mins,busy=sys.argv[1:7]; extra=sys.argv[7] if len(sys.argv)>7 else 'PS2X_ERROR_BOX=0'
A=Path(__file__).resolve().parent
sys.argv=['sweep.py',tag,mapsf,exe,launcher,'10',extra]
g=runpy.run_path(str(A/'sweep.py'),run_name='lib'); G=g['warp'].__globals__; say=g['say']; RL=G['B']/'run.log'
K=C.WinDLL('kernel32',use_last_error=True); K.OpenThread.restype=K.OpenProcess.restype=T.HANDLE
K.GetThreadDescription.argtypes=[T.HANDLE,C.POINTER(C.c_void_p)]; K.SetThreadPriority.argtypes=[T.HANDLE,C.c_int]; K.GetThreadPriority.argtypes=[T.HANDLE]
K.SetPriorityClass.argtypes=[T.HANDLE,T.DWORD]; K.CloseHandle.argtypes=[T.HANDLE]; K.GetPriorityClass.argtypes=[T.HANDLE]
K.CreateToolhelp32Snapshot.restype=T.HANDLE
class TE(C.Structure): _fields_=[('sz',T.DWORD),('u',T.DWORD),('tid',T.DWORD),('pid',T.DWORD),('bp',C.c_long),('dp',C.c_long),('fl',T.DWORD)]
K.Thread32First.argtypes=K.Thread32Next.argtypes=[T.HANDLE,C.POINTER(TE)]
def threads(pid):
    s=K.CreateToolhelp32Snapshot(4,0); e=TE(); e.sz=C.sizeof(e); r=[]; ok=K.Thread32First(s,C.byref(e))
    while ok:
        if e.pid==pid:
            h=K.OpenThread(0x0800|0x0020|0x0040,False,e.tid)
            if h:
                p=C.c_void_p(); n=''
                if K.GetThreadDescription(h,C.byref(p))>=0 and p.value: n=C.wstring_at(p.value)
                r.append((n,h,K.GetThreadPriority(h)))
        ok=K.Thread32Next(s,C.byref(e))
    K.CloseHandle(s); return r
CRIT=re.compile(os.environ.get('CRIT','GameThread|MTVU|GSFront|vu1par'),re.I)
th=[];ph=None
K.QueryThreadCycleTime.argtypes=[T.HANDLE,C.POINTER(C.c_ulonglong)]
def cycles():
    n=0
    for nm,h,_ in th:
        if nm==os.environ.get('CYC'):
            v=C.c_ulonglong(); K.QueryThreadCycleTime(h,C.byref(v)); n+=v.value
    return n
cyc=collections.defaultdict(list)
def mode(m):
    if os.environ.get('ABFILE'):
        f=Path(os.environ['ABFILE'])
        if m=='N': f.write_text('off')
        else: f.unlink(missing_ok=True)
        return
    for n,h,p0 in th:
        if CRIT.search(n): K.SetThreadPriority(h,2 if m in 'BDE' else p0)
        elif n=='GSWorker': K.SetThreadPriority(h,2 if m=='E' else p0)
    assert K.SetPriorityClass(ph,0x8000 if m in 'CD' else 0x20),C.get_last_error()
maps=[x.strip() for x in open(mapsf) if x.strip()]; mi=0; res=collections.defaultdict(list); blocks=[]; cur={}; order=[]
MODES=os.environ.get('MODES','ABCD'); bg=None
def finish():
    if bg: bg.stdin.close(); bg.wait(10)
    G['kill']()
t00=None
try:
    while t00 is None or time.time()-t00<float(mins)*60:
        if g['userplays'](): say('USER IS PLAYING'); break
        if G['pid'] is None or not g['alive']():
            g['boot'](); th=threads(G['pid']); ph=K.OpenProcess(0x0200|0x0400,False,G['pid'])
            say('threads:',collections.Counter((n or '(no name)',p) for n,h,p in th))
            if int(busy) and bg is None: bg=subprocess.Popen(['py','-3.11','-I',str(A/'bgload.py'),busy],stdin=subprocess.PIPE)
            t00=t00 or time.time(); jump=0
            if os.environ.get('AFF'): K.SetProcessAffinityMask.argtypes=[T.HANDLE,C.c_size_t]; assert K.SetProcessAffinityMask(ph,int(os.environ['AFF'],16)); say('affinity',os.environ['AFF'])
            order=[]; cur={}; stuck=0
        if time.time()-jump>85 and not os.environ.get('NOJUMP'):
            st=g['state']()
            if st and st[1]: g['warp'](st[0],maps[mi%len(maps)]); mi+=1; jump=time.time(); order=[]; cur={}; g['newlog'](); time.sleep(6); g['newlog'](); stuck=0
            else:
                stuck+=1; time.sleep(1)
                if stuck>40: G['kill'](); continue
        if not order:
            cur={}; order=list(MODES); random.shuffle(order)
        m=order.pop(); mode(m); g['newlog'](); d=''; t=time.time(); skip=True
        while time.time()-t<14:
            time.sleep(.05); d+=g['newlog'](); f=re.findall(r'uploads_per_s=([\d.]+) guest_vblank_per_s=([\d.]+)',d)
            if f and skip: skip=False; c0=cycles(); t1=time.time(); d=d[d.rfind('guest_vblank_per_s'):][20:]; continue   # the line that still covers the mode before
            if f and not skip: cur[m]=(float(f[-1][1]),float(f[-1][0])); res[m].append(cur[m]); cyc[m].append((cycles()-c0)/1e6/max(1,cur[m][1]*(time.time()-t1))); break
        if len(cur)==len(MODES): blocks.append(cur); cur={}
finally:
    finish()
    if os.environ.get('ABFILE'): Path(os.environ['ABFILE']).unlink(missing_ok=True)
say(len(blocks),'full blocks')
for sel,nm in ((lambda b:True,'all'),(lambda b:S.mean(x[0] for x in b.values())<57 or S.mean(x[1] for x in b.values())<52,'slow blocks')):
    bl=[b for b in blocks if sel(b)]
    if len(bl)<2: say(nm,len(bl)); continue
    for m in MODES:
        dv=[b[m][0]-b[MODES[0]][0] for b in bl]; dp=[b[m][1]-b[MODES[0]][1] for b in bl]; se=S.stdev(dp)/len(dp)**.5
        say(f"{nm} n={len(bl)} {m}: vblanks {S.mean(b[m][0] for b in bl):.1f} pictures {S.mean(b[m][1] for b in bl):.1f} | against {MODES[0]}: {S.mean(dv):+.1f} vblanks, {S.mean(dp):+.1f} +-{se:.1f} pictures, better in {sum(x>0.3 for x in dp)}, worse in {sum(x<-0.3 for x in dp)}")
if os.environ.get('CYC'):
    for m in MODES: say(f"{os.environ['CYC']} {m}: {S.mean(cyc[m]):.3f} million cycles per picture (median {S.median(cyc[m]):.3f}, n={len(cyc[m])})")
