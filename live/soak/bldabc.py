"""bldab.py <tag> <maps> <order, e.g. ABBA> <A> <B>: builds against each other. Each run boots one build (ps2EntryRunner.vulkan-<name>.exe), loads the
save and jumps through the same areas without any input; per area 12 s: processor cycles per picture of the main threads and pictures/s."""
import sys,time,runpy,re,os,collections,statistics as S,ctypes as C
from ctypes import wintypes as T
from pathlib import Path
tag,mapsf,order=sys.argv[1:4]; N=dict(zip('ABCD',sys.argv[4:8])); A=Path(__file__).resolve().parent
sys.argv=['sweep.py',tag,mapsf,'x','x','10','PS2X_ERROR_BOX=0']
g=runpy.run_path(str(A/'sweep.py'),run_name='lib'); G=g['warp'].__globals__; say=g['say']
K=C.WinDLL('kernel32',use_last_error=True); K.OpenThread.restype=T.HANDLE; K.GetThreadDescription.argtypes=[T.HANDLE,C.POINTER(C.c_void_p)]
K.QueryThreadCycleTime.argtypes=[T.HANDLE,C.POINTER(C.c_ulonglong)]; K.CreateToolhelp32Snapshot.restype=T.HANDLE; K.CloseHandle.argtypes=[T.HANDLE]
class TE(C.Structure): _fields_=[('sz',T.DWORD),('u',T.DWORD),('tid',T.DWORD),('pid',T.DWORD),('bp',C.c_long),('dp',C.c_long),('fl',T.DWORD)]
K.Thread32First.argtypes=K.Thread32Next.argtypes=[T.HANDLE,C.POINTER(TE)]
def cycles(pid):
    s=K.CreateToolhelp32Snapshot(4,0); e=TE(); e.sz=C.sizeof(e); r=collections.Counter(); ok=K.Thread32First(s,C.byref(e))
    while ok:
        if e.pid==pid:
            h=K.OpenThread(0x0840,False,e.tid)
            if h:
                p=C.c_void_p(); n=''
                if K.GetThreadDescription(h,C.byref(p))>=0 and p.value: n=C.wstring_at(p.value)
                v=C.c_ulonglong(); K.QueryThreadCycleTime(h,C.byref(v)); r[re.sub(r'\s*#?\d+$','',n) or '(no name)']+=v.value/1e6; K.CloseHandle(h)
        ok=K.Thread32Next(s,C.byref(e))
    K.CloseHandle(s); return r
pad=A/f'{tag}.load.pad'; pad.write_text('wait 15000\nrepeat 8 start 400 1500\ncross 400 3000\ncross 400 3000\nup 400 1000\ncross 400 15000\ncross 400 12000\n'); os.environ['SWEEP_PAD']=str(pad)
maps=[x.strip() for x in open(mapsf) if x.strip()]; R=collections.defaultdict(lambda: collections.defaultdict(list))
try:
    for k in order:
        G['exe'],G['launcher']=f'ps2EntryRunner.vulkan-{N[k]}.exe',f'run-{N[k]}-test.cmd'
        if g['userplays'](): say('USER IS PLAYING'); break
        g['boot']()
        for m in maps:
            if g['userplays'](): break
            for _ in range(40):
                st=g['state']()
                if st and st[1]: break
                time.sleep(1)
            else: say(k,m,'cannot jump'); continue
            g['warp'](st[0],m); t=time.time()
            while time.time()-t<20 and not ((s:=g['state']()) and s[2]==m): time.sleep(.5)
            time.sleep(7); g['newlog'](); c0=cycles(G['pid']); l0=g['load'](); time.sleep(12.5); c1=cycles(G['pid']); l1=g['load'](); d=l1[2]-l0[2]
            f=[(float(a),float(b)) for a,b in re.findall(r'uploads_per_s=([\d.]+) guest_vblank_per_s=([\d.]+)',g['newlog']())]
            if not f: say(k,m,'no pictures'); continue
            pic=S.mean(x[0] for x in f); vb=S.mean(x[1] for x in f); c={n:(c1[n]-c0[n])/d/max(pic,1) for n in c1}
            c['ALL']=sum(c.values()); c['pictures/s']=pic; c['vblanks/s']=vb; c['others']=((l1[0]-l0[0])-(l1[1]-l0[1]))/d
            for n,v in c.items(): R[m][n].append((k,v))
            say(k,m,'pictures %.1f vblanks %.1f others %.1f cores |'%(pic,vb,c['others']),' '.join('%s %.1f'%(n[:12],v) for n,v in sorted(c.items(),key=lambda x:-x[1]) if n not in('pictures/s','vblanks/s','others'))[:230])
        g['kill']()
finally: g['kill']()
names=[n for n,_ in collections.Counter({n:sum(v for _,v in R[m][n]) for m in R for n in R[m]}).most_common(16)]
for X in sorted(N)[1:]:
    say('million cycles per picture, '+N[X]+' against '+N['A']+' (mean over areas of the ratio of medians)')
    for n in names:
        q=[]
        for m in R:
            a=[v for k,v in R[m].get(n,[]) if k=='A']; b=[v for k,v in R[m].get(n,[]) if k==X]
            if a and b and S.median(a)>0.05: q.append((S.median(b)/S.median(a),m,S.median(a),S.median(b)))
        if q: say('%-14s %+.1f%% +-%.1f  A %.2f B %.2f  | '%(n,(S.mean(x[0] for x in q)-1)*100,100*S.stdev([x[0] for x in q]+[q[0][0]])/len(q)**.5,S.mean(x[2] for x in q),S.mean(x[3] for x in q)),' '.join('%s%+.0f'%(x[1][:5],(x[0]-1)*100) for x in q))
