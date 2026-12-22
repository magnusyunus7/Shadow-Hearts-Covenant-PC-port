"""cycles.py <a.exe> <b.exe> <rounds> <capture>...: processor cycles of a whole replay with one drawing thread, both programs in turn; other programs
hardly change it"""
import subprocess,sys,os,ctypes as C,threading
K=C.WinDLL('kernel32'); K.QueryProcessCycleTime.argtypes=[C.c_void_p,C.POINTER(C.c_ulonglong)]
a,b,n=os.path.abspath(sys.argv[1]),os.path.abspath(sys.argv[2]),int(sys.argv[3]); env=dict(os.environ,PS2X_GS_WORKERS='1')
def run(x,c):
    p=subprocess.Popen([x,'cpu','vulkan-prototype/batched/sprite.spv','1',c,c+'.gif'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,env=env); p.wait(); t=C.c_ulonglong(); K.QueryProcessCycleTime(int(p._handle),C.byref(t)); return t.value/1e9
def one(c):
    f='claude-stab/cap-%s.bin'%c; ta,tb=[],[]
    for i in range(n):
        for x,t in ((a,ta),(b,tb)) if i%2==0 else ((b,tb),(a,ta)): t.append(run(x,f))
    print('%-8s old %s new %s  best %+.1f%%'%(c,' '.join('%.2f'%v for v in ta),' '.join('%.2f'%v for v in tb),(min(tb)/min(ta)-1)*100),flush=True)
for c in sys.argv[4:]: one(c)
