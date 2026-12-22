"""multi.py <secs> <capture> <name=exe>...: cycles of one replay with one drawing thread, programs in turn; median of the ratio to the first within a round"""
import subprocess,sys,os,ctypes as C,time,statistics as S
K=C.WinDLL('kernel32'); K.QueryProcessCycleTime.argtypes=[C.c_void_p,C.POINTER(C.c_ulonglong)]
secs,cap=float(sys.argv[1]),sys.argv[2]; X=[a.split('=',1) for a in sys.argv[3:]]; env=dict(os.environ,PS2X_GS_WORKERS='1'); f=f'claude-stab/cap-{cap}.bin'; T={n:[] for n,_ in X}; t0=time.time()
i=0
while time.time()-t0<secs:
    for n,x in (X if i%2==0 else X[::-1]):
        p=subprocess.Popen([os.path.abspath(x),'cpu','vulkan-prototype/batched/sprite.spv','1',f,f+'.gif'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,env=env); p.wait(); t=C.c_ulonglong(); K.QueryProcessCycleTime(int(p._handle),C.byref(t)); T[n].append(t.value/1e9)
    i+=1
b=T[X[0][0]]; print('%-8s %d rounds'%(cap,i),'  '.join('%s med %+.1f%% min %+.1f%%'%(n,(S.median(v/w for v,w in zip(T[n],b))-1)*100,(min(T[n])/min(b)-1)*100) for n,_ in X[1:]),flush=True)
