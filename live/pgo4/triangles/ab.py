"""ab.py <rounds> <passes> <name=exe[@K=V..]>... -- <capture files>: cycles of the threads named GSHelper (they sleep when idle) in replays with two workers, programs in turns (A B B A);
per capture the ratio of minima and of medians to the first. PS2X_GS_WORKERS=1 would not do: it draws triangles pixel by pixel through the page cache."""
import subprocess,sys,os,ctypes as C,statistics as S,time
from ctypes import wintypes as T
K=C.WinDLL('kernel32'); K.OpenThread.restype=T.HANDLE; K.QueryThreadCycleTime.argtypes=[T.HANDLE,C.POINTER(C.c_ulonglong)]; K.GetThreadDescription.argtypes=[T.HANDLE,C.POINTER(C.c_void_p)]; K.CloseHandle.argtypes=[T.HANDLE]
class TE(C.Structure): _fields_=[('sz',T.DWORD),('u',T.DWORD),('tid',T.DWORD),('pid',T.DWORD),('bp',C.c_long),('dp',C.c_long),('fl',T.DWORD)]
K.CreateToolhelp32Snapshot.restype=T.HANDLE; K.Thread32First.argtypes=K.Thread32Next.argtypes=[T.HANDLE,C.POINTER(TE)]
def run(cmd,env):
    p=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,env=env); H={}
    while p.poll() is None:
        s=K.CreateToolhelp32Snapshot(4,0); e=TE(); e.sz=C.sizeof(e); ok=K.Thread32First(s,C.byref(e))
        while ok:
            if e.pid==p.pid and e.tid not in H:
                h=K.OpenThread(0x0840,False,e.tid); d=C.c_void_p()
                if h and K.GetThreadDescription(h,C.byref(d))>=0 and d.value and C.wstring_at(d.value)=='GSHelper': H[e.tid]=h
                elif h: K.CloseHandle(h)
            ok=K.Thread32Next(s,C.byref(e))
        K.CloseHandle(s); time.sleep(.004)
    t=0
    for h in H.values(): v=C.c_ulonglong(); K.QueryThreadCycleTime(h,C.byref(v)); t+=v.value; K.CloseHandle(h)
    if os.environ.get('SHOW'): print(len(H),'helpers',t/1e9)
    return t/1e9 if len(H)==int(env['PS2X_GS_WORKERS'])*int(cmd[3]) else None # each pass starts its own helpers; one was missed
if __name__=='__main__':
    r,ps=int(sys.argv[1]),sys.argv[2]; i=sys.argv.index('--'); X=[a.split('=',1) for a in sys.argv[3:i]]; env=dict(os.environ,PS2X_GS_WORKERS=os.environ.get('W','2'),PS2X_GS_BAND_SHIFT='4'); G={n:[] for n,_ in X}
    for f in sys.argv[i+1:]:
        R={n:[] for n,_ in X}
        for k in range(r):
            for n,x in (X if k%2==0 else X[::-1]):
                x,*e=x.split('@'); v=None
                while v is None: v=run([os.path.abspath(x),'cpu','vulkan-prototype/batched/sprite.spv',ps,f,f+'.gif'],dict(env,**dict(q.split('=') for q in e)))
                R[n].append(v)
        b=R[X[0][0]]
        if not min(b): print(f,'no helpers'); continue
        for n,_ in X[1:]: G[n].append(S.median(R[n])/S.median(b)-1)
        print('%-22s %6.2f Gcyc (%.2f-%.2f)'%(os.path.basename(f)[:22],S.median(b),min(b),max(b)),'  '.join('%s med %+.1f%% min %+.1f%%'%(n,(S.median(R[n])/S.median(b)-1)*100,(min(R[n])/min(b)-1)*100) for n,_ in X[1:]),flush=True)
    for n in G:
        if G[n]: print(n,'mean of medians %+.2f%%'%(100*S.mean(G[n])))
