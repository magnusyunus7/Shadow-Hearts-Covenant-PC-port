"""memfollow.py <out file> <seconds>: private memory and page faults of whichever ps2EntryRunner is running, every 30 s, also across restarts."""
import sys,time,ctypes as C,subprocess,re
from ctypes import wintypes as T
class P(C.Structure): _fields_=[('cb',T.DWORD),('pf',T.DWORD)]+[(n,C.c_size_t) for n in 'peakws ws a b c d page peakpage priv'.split()]
K=C.WinDLL('kernel32'); K.OpenProcess.restype=T.HANDLE; K.CloseHandle.argtypes=[T.HANDLE]
F=K.K32GetProcessMemoryInfo; F.argtypes=[T.HANDLE,C.c_void_p,T.DWORD]
end=time.time()+float(sys.argv[2]); o=open(sys.argv[1],'a',buffering=1); first={}
while time.time()<end:
    t=subprocess.run(['tasklist','/fo','csv','/nh'],capture_output=True,text=True,errors='replace').stdout
    for n,p in re.findall(r'^"(ps2EntryRunner[^"]*)","(\d+)"',t,re.M):
        h=K.OpenProcess(0x1000,False,int(p)); m=P(); m.cb=C.sizeof(m)
        if h and F(h,C.byref(m),m.cb):
            s=first.setdefault(p,time.time())
            o.write('%s %s %s min %.1f private %.1f ws %.1f faults %d\n'%(time.strftime('%H:%M:%S'),n[21:-4],p,(time.time()-s)/60,m.priv/2**20,m.ws/2**20,m.pf))
        if h: K.CloseHandle(h)
    time.sleep(30)
