"""bench.py <a.exe> <b.exe> <rounds>: best pass of every capture with one drawing thread, both programs in turn, on processor thread 2 only"""
import subprocess,sys,re,glob,os,statistics as S,ctypes
K=ctypes.WinDLL('kernel32'); K.GetCurrentProcess.restype=ctypes.c_void_p; K.SetProcessAffinityMask.argtypes=[ctypes.c_void_p,ctypes.c_size_t]; K.SetProcessAffinityMask(K.GetCurrentProcess(),0x4)
a,b,n=os.path.abspath(sys.argv[1]),os.path.abspath(sys.argv[2]),int(sys.argv[3]); env=dict(os.environ,PS2X_GS_WORKERS='1'); caps=[c for c in sorted(glob.glob('claude-stab/cap-*.bin')) if os.path.exists(c+'.gif')]
def run(x,c):
    r=subprocess.run([x,'cpu','vulkan-prototype/batched/sprite.spv','2',c,c+'.gif'],capture_output=True,text=True,errors='replace',env=env).stdout; m=re.findall(r'best=([\d.]+)s.*vram=(\w+)',r); return float(m[-1][0]),m[-1][1]
R=[]
for c in caps:
    ta,tb=[],[]
    for i in range(n):
        for x,t in ((a,ta),(b,tb)) if i%2==0 else ((b,tb),(a,ta)): v,h=run(x,c); t.append(v)
    R.append(min(tb)/min(ta)); print('%-22s %.3f %.3f  %+.1f%%'%(os.path.basename(c),min(ta),min(tb),(R[-1]-1)*100),flush=True)
print('mean change of the time %+.2f%%, median %+.2f%%'%((S.mean(R)-1)*100,(S.median(R)-1)*100))
